"""An in-memory address book for checked JNI. No device data is opened."""

TYPES = {
    'android.database.ContactCursor': '''
        import java.util.*;
        public final class ContactCursor extends Cursor {
            private final List<String> projection;
            private final List<Map<String,String>> rows;
            private int position = -1;
            public ContactCursor(String[] columns, List<Map<String,String>> rows) {
                super(0);
                this.projection = List.of(columns);
                this.rows = rows;
            }
            public int getColumnIndexOrThrow(String key) {
                int col = projection.indexOf(key);
                if (col < 0) throw new IllegalArgumentException("missing column " + key);
                return col;
            }
            public boolean moveToNext() { return ++position < rows.size(); }
            public String getString(int column) {
                if (android.content.AddressBook.mode == 1 && position == 0)
                    throw new IllegalStateException("permission revoked");
                return rows.get(position).get(projection.get(column));
            }
            public long getLong(int column) { return Long.parseLong(getString(column)); }
        }''',
    'android.content.ContentProviderResult': '''
        public final class ContentProviderResult {
            public final android.net.Uri uri;
            ContentProviderResult(android.net.Uri result) { uri = result; }
        }''',
    'android.content.ContentProviderOperation': '''
        import android.net.Uri;
        import java.util.*;
        public final class ContentProviderOperation {
            final String kind, uri;
            final Map<String,String> values = new HashMap<>();
            Integer backReference, expected;
            String selection;
            String[] arguments;
            ContentProviderOperation(String kind, Uri uri) { this.kind = kind; this.uri = uri.value; }
            public static Builder newInsert(Uri uri) { return new Builder("insert", uri); }
            public static Builder newUpdate(Uri uri) { return new Builder("update", uri); }
            public static Builder newDelete(Uri uri) { return new Builder("delete", uri); }
            public static Builder newAssertQuery(Uri uri) { return new Builder("assert", uri); }
            public static final class Builder {
                private final ContentProviderOperation operation;
                Builder(String kind, Uri uri) { operation = new ContentProviderOperation(kind, uri); }
                public Builder withValue(String key, Object value) {
                    operation.values.put(key, (String)value);
                    return this;
                }
                public Builder withValueBackReference(String key, int index) {
                    if (!key.equals("raw_contact_id")) throw new IllegalArgumentException(key);
                    operation.backReference = index;
                    return this;
                }
                public Builder withExpectedCount(int count) { operation.expected = count; return this; }
                public Builder withSelection(String query, String[] args) {
                    operation.selection = query;
                    operation.arguments = args;
                    return this;
                }
                public ContentProviderOperation build() { return operation; }
            }
        }''',
    'android.content.ContentValues': '''
        public class ContentValues {
            private final java.util.Map<String, String> row = new java.util.HashMap<>();
            public void put(String k, String v) { row.put(k, v); }
            public String get(String k) { return row.get(k); }
        }''',
    'android.content.AddressBook': '''
        import android.database.*;
        import android.net.Uri;
        import java.util.*;
        public class AddressBook {
            private static final String CAL = "content://com.android.calendar/";
            private static final String BASE = "content://com.android.contacts/";
            private static final String RAW = BASE + "raw_contacts", DATA = BASE + "data";
            private static final String MIME = "vnd.android.cursor.item/";
            private static final String CID = "4200000001", RID = "4300000001";
            public static int mode;
            public void setMode(int value) { mode = value; }
            private long version = 4400000001L;
            private int committed, attempts;
            public int attempts() { return attempts; }
            private final Map<String,Map<String,String>> data = new LinkedHashMap<>();
            public AddressBook() {
                add("10", "name", "Ada Marie Lee", "Ada Marie", "Lee");
                data.get("10").put("data5", "Middle");
                add("11", "organization", "Imaging", "1", "");
                add("12", "phone_v2", "111", "3", "");
                add("13", "phone_v2", "222", "1", "");
                add("14", "email_v2", "user@example.org", "2", "");
                add("15", "note", "keep this", "", "");
            }
            void add(String id, String kind, String v1, String v2, String v3) {
                Map<String,String> row = new HashMap<>();
                row.put("_id", id);
                row.put("raw_contact_id", RID);
                row.put("contact_id", CID);
                row.put("mimetype", MIME + kind);
                row.put("data1", v1);
                row.put("data2", v2);
                row.put("data3", v3);
                data.put(id, row);
            }
            public Cursor query(Uri uri, String[] projection, String query, String[] args, String order) {
                if (mode == 2) return null;
                List<Map<String,String>> rows = new ArrayList<>();
                if (uri.value.equals(CAL + "calendars")) {
                    rows.add(Map.of("_id","1","calendar_access_level","200"));
                    rows.add(Map.of("_id","2","calendar_access_level","500"));
                } else if (uri.value.equals(CAL + "events") || uri.value.equals(CAL + "events/17")) {
                    rows.add(Map.of("_id","17","dtstart","1700000000000","dtend","1700000060000",
                        "title","Talk","allDay","0","eventTimezone","Asia/Kathmandu","eventLocation","Hall"));
                } else if (uri.value.equals(BASE + "contacts")) {
                    rows.add(Map.of("_id", CID, "display_name", "Ada Marie Lee"));
                } else if (uri.value.equals(RAW)) {
                    if (args != null && List.of(args).contains("900")) {
                        if (committed == 2)
                            rows.add(Map.of("_id", "900", "contact_id", "990", "version", "7"));
                    } else {
                        rows.add(Map.of("_id", RID, "contact_id", CID, "version", String.valueOf(version)));
                        if (mode == 3) rows.add(Map.of("_id", "999", "contact_id", CID, "version", "1"));
                    }
                } else if (uri.value.equals(DATA)) {
                    if (args == null || !List.of(args).contains(CID))
                        throw new IllegalArgumentException("unbounded data query");
                    rows.addAll(data.values());
                } else throw new IllegalArgumentException(uri.value);
                return new ContactCursor(projection, rows);
            }
            private void check(boolean ok) {
                if (!ok) throw new IllegalArgumentException("unexpected operation");
            }
            public ContentProviderResult[] applyBatch(String authority, ArrayList<ContentProviderOperation> ops) {
                attempts++;
                check(authority.equals("com.android.contacts"));
                ContentProviderResult[] result = new ContentProviderResult[ops.size()];
                ContentProviderOperation first = ops.get(0);
                check(first.uri.equals(RAW));
                if (first.kind.equals("insert")) {
                    check(committed == 1 && first.values.keySet().equals(Set.of("account_name", "account_type")));
                    check(first.values.values().stream().allMatch(Objects::isNull));
                    Map<String,String> fields = new HashMap<>();
                    for (ContentProviderOperation op : ops.subList(1, ops.size())) {
                        check(op.kind.equals("insert") && op.uri.equals(DATA) && op.backReference == 0);
                        check(!op.values.containsKey("data5"));
                        String kind = op.values.get("mimetype");
                        fields.put(kind, op.values.get(kind.equals(MIME+"name") ? "data2" : "data1"));
                    }
                    check(fields.equals(Map.of(MIME+"name", "Jin", MIME+"organization", "Lens",
                        MIME+"phone_v2", "555", MIME+"email_v2", "new@example.org")));
                    result[0] = new ContentProviderResult(Uri.parse(RAW + "/900"));
                } else {
                    check(first.kind.equals("assert") && first.expected == 1);
                    check(first.selection.contains("contact_id") && CID.equals(first.arguments[0]));
                    check(first.values.equals(Map.of("_id", RID, "version", String.valueOf(version))));
                    Map<String,Map<String,String>> next = new LinkedHashMap<>();
                    data.forEach((key,row) -> next.put(key,new HashMap<>(row)));
                    for (ContentProviderOperation op : ops.subList(1, ops.size())) {
                        check(op.uri.startsWith(DATA + "/") && op.expected == 1);
                        String key = Uri.parse(op.uri).getLastPathSegment();
                        if (op.kind.equals("delete")) {
                            check(key.equals("12"));
                            next.remove(key);
                        } else {
                            check(op.kind.equals("update") && (key.equals("10") || key.equals("11")));
                            next.get(key).putAll(op.values);
                        }
                    }
                    check(next.get("10").get("data2").equals("Grace"));
                    check(next.get("10").get("data5").equals("Middle"));
                    check(next.get("11").get("data1").equals("Observatory"));
                    check(!next.containsKey("12") && next.get("13").get("data2").equals("1"));
                    check(next.get("15").get("data1").equals("keep this"));
                    if (mode == 4) throw new IllegalStateException("provider rolled back");
                    data.clear();
                    data.putAll(next);
                    version++;
                }
                committed++;
                return result;
            }
            public Uri insert(Uri uri, ContentValues values) {
                check(uri.value.equals(CAL + "events") && "2".equals(values.get("calendar_id")));
                check("GMT-03:30".equals(values.get("eventTimezone")));
                check("1700000000000".equals(values.get("dtstart")));
                return Uri.parse(CAL + "events/18");
            }
            public int update(Uri uri, ContentValues values, String where, String[] args) {
                check(uri.value.equals(CAL + "events/17") && "Updated".equals(values.get("title")));
                check("Asia/Kathmandu".equals(values.get("eventTimezone")));
                return mode == 5 ? 0 : 1;
            }
            public int delete(Uri uri, String where, String[] values) {
                if (uri.value.equals(CAL + "events/18")) return 1;
                check(uri.value.equals(BASE + "contacts/990") && committed == 2);
                return 1;
            }
        }'''
}
