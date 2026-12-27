"""Small Activity, Intent and ClipData types for the checked JVM test."""

TYPES = {
    'android.content.Intent': '''
        public class Intent {
            public String action, type, title;
            public boolean openable, multiple;
            public int limit;
            public Class<?> target;
            private android.net.Uri uri;
            private ClipData clip;
            public Intent() {}
            public Intent(String action) { this.action = action; }
            public Intent(Context app, Class<?> receiver) { target = receiver; }
            public Intent setAction(String text) { action = text; return this; }
            public Intent setType(String value) { type = value; return this; }
            public Intent addCategory(String key) {
                if ("android.intent.category.OPENABLE".equals(key)) openable = true;
                return this;
            }
            public Intent putExtra(String key, boolean value) {
                if ("android.intent.extra.ALLOW_MULTIPLE".equals(key)) multiple = value;
                return this;
            }
            public Intent putExtra(String key, String value) {
                if ("android.intent.extra.TITLE".equals(key)) title = value;
                return this;
            }
            public Intent putExtra(String key, int value) {
                if ("android.provider.extra.PICK_IMAGES_MAX".equals(key)) limit = value;
                return this;
            }
            public android.net.Uri getData() { return uri; }
            public ClipData getClipData() { return clip; }
            public Intent answer(int count) {
                if (count == 1) uri = android.net.Uri.parse("content://sample/one");
                if (count > 1) clip = new ClipData(count);
                return this;
            }
        }''',
    'android.content.ClipData': '''
        public final class ClipData {
            private final int count;
            public ClipData(int count) { this.count = count; }
            public int getItemCount() { return count; }
            public Item getItemAt(int index) {
                if (index < 0 || index >= count) throw new IndexOutOfBoundsException();
                return new Item(index);
            }
            public static final class Item {
                private final int index;
                public Item(int index) { this.index = index; }
                public android.net.Uri getUri() {
                    return android.net.Uri.parse("content://sample/" + index);
                }
            }
        }''',
    'android.content.ContentResolver': '''
        public final class ContentResolver extends AddressBook {
            public int grants;
            public void takePersistableUriPermission(android.net.Uri uri, int mode) {
                if (mode != 1 || uri == null) throw new IllegalArgumentException();
                grants++;
            }
        }''',
    'android.provider.MediaStore': """
        public final class MediaStore {
            public static int getPickImagesMaxLimit() { return 8; }
        }""",
    'android.app.Activity': '''
        import android.content.ContentResolver;
        import android.content.Intent;
        public final class Activity extends android.content.Context {
            private int code;
            private Intent last;
            private final ContentResolver resolver = new ContentResolver();
            public ContentResolver getContentResolver() { return resolver; }
            public void startActivityForResult(Intent intent, int requestCode) {
                if (requestCode <= 0) throw new IllegalArgumentException();
                code = requestCode;
                last = intent;
            }
            public int requestCode() { return code; }
            public int grants() { return resolver.grants; }
            public boolean openedDocument() {
                return last != null && last.openable && !last.multiple &&
                       "android.intent.action.OPEN_DOCUMENT".equals(last.action) &&
                       "text/plain".equals(last.type);
            }
            public boolean openedPhotos() {
                return last != null && last.limit == 2 && last.type == null &&
                       "android.provider.action.PICK_IMAGES".equals(last.action);
            }
            public Intent answer(int count) { return new Intent().answer(count); }
        }''',
}
