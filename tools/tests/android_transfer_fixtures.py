"""Minimal Android contracts used by the checked-JNI host test.

Work request descriptors follow the bytecode of androidx.work:work-runtime
2.10.1 used by the application template, including erased Builder return types.
"""

TYPES = {
    'android.net.Uri': '''
        public final class Uri {
            public final String value;
            private Uri(String value) { this.value = value; }
            @Override public String toString() { return value; }
            public String getLastPathSegment() { return value.substring(value.lastIndexOf('/') + 1); }
            public static Uri parse(String text) { return new Uri(text); }
            public static Uri fromFile(java.io.File file) { return new Uri(file.getPath()); }
        }''',
    'android.database.Cursor': '''
        public class Cursor {
            public static int open;
            public static boolean missingColumn;
            public static int status = 2;
            private boolean advanced;
            private final long id;
            public Cursor(long id) { this.id = id; open++; }
            public void close() { open--; }
            public boolean moveToNext() {
                if (advanced || id < 0) return false;
                advanced = true;
                return true;
            }
            public int getColumnIndexOrThrow(String name) {
                int index = getColumnIndex(name);
                if (index < 0) throw new IllegalArgumentException(name);
                return index;
            }
            public int getColumnIndex(String name) {
                if (missingColumn && name.equals("bytes_so_far")) return -1;
                return java.util.List.of("_id", "status", "bytes_so_far", "total_size").indexOf(name);
            }
            public long getLong(int col) {
                if (col == 0) return id;
                if (col == 2) return status == 8 ? 7000000000L : 5000000000L;
                if (col == 3) return 7000000000L;
                throw new IllegalArgumentException("bad long column " + col);
            }
            public int getInt(int col) {
                if (col != 1) throw new IllegalArgumentException("bad status column");
                return status;
            }
        }''',
    'android.app.DownloadManager': '''
        import android.net.Uri;
        import android.database.Cursor;
        public final class DownloadManager {
            static long id = 4300000000L;
            final java.util.Set<Long> active = new java.util.HashSet<>();
            public static final class Request {
                Uri source, target;
                CharSequence title;
                public Request(Uri source) { this.source = source; }
                public Request setTitle(CharSequence title) { this.title = title; return this; }
                public Request setDestinationUri(Uri target) { this.target = target; return this; }
            }
            public static final class Query {
                long filter;
                public Query setFilterById(long... ids) {
                    if (ids.length != 1) throw new IllegalArgumentException("wrong filter");
                    filter = ids[0]; return this;
                }
            }
            public long enqueue(Request request) {
                if (request.title == null || request.source == null || request.target == null)
                    throw new IllegalArgumentException("incomplete request");
                active.add(++id);
                return id;
            }
            public Cursor query(Query request) {
                if (request.filter == 0) throw new IllegalArgumentException("query needs an ID");
                return new Cursor(active.contains(request.filter) ? request.filter : -1);
            }
            public int remove(long... ids) {
                if (ids.length != 1 || !active.remove(ids[0]))
                    throw new IllegalArgumentException("bad cancel ID");
                return 1;
            }
        }''',
    'sample.TransferWorker': 'public class TransferWorker {}',
    'androidx.work.Operation': 'public class Operation {}',
    'androidx.work.Data': '''
        public class Data {
            final java.util.Map<String,String> values = new java.util.HashMap<>();
            public static final class Builder {
                final Data data = new Data();
                public Builder putString(String key, String value) {
                    data.values.put(key, value); return this;
                }
                public Data build() { return data; }
            }
        }''',
    'androidx.work.WorkRequest': '''
        public abstract class WorkRequest {
            final java.util.UUID id = java.util.UUID.randomUUID();
            final Data input;
            protected WorkRequest(Data input) { this.input = input; }
            public java.util.UUID getId() { return id; }
            public abstract static class Builder<B extends Builder<B,W>, W extends WorkRequest> {
                Data input;
                protected abstract B self();
                public final B setInputData(Data input) { this.input = input; return self(); }
                protected abstract W buildInternal();
                public final W build() { return buildInternal(); }
            }
        }''',
    'androidx.work.OneTimeWorkRequest': '''
        public class OneTimeWorkRequest extends WorkRequest {
            OneTimeWorkRequest(Data input) { super(input); }
            public static final class Builder extends WorkRequest.Builder<Builder,OneTimeWorkRequest> {
                public Builder(Class<?> worker) {
                    if (worker != sample.TransferWorker.class) throw new IllegalArgumentException("worker");
                }
                protected Builder self() { return this; }
                protected OneTimeWorkRequest buildInternal() { return new OneTimeWorkRequest(input); }
            }
        }''',
    'com.google.common.util.concurrent.ListenableFuture': '''
        public interface ListenableFuture<V> extends java.util.concurrent.Future<V> {}''',
    'androidx.work.WorkInfo': '''
        public class WorkInfo {
            public enum State { RUNNING, SUCCEEDED, FAILED, CANCELLED }
            public static State state = State.RUNNING;
            public State getState() { return state; }
        }''',
    'androidx.work.WorkManager': '''
        import java.util.UUID;
        import com.google.common.util.concurrent.ListenableFuture;
        public class WorkManager {
            private static final WorkManager manager = new WorkManager();
            private UUID id;
            public static WorkManager getInstance(android.content.Context app) { return manager; }
            public Operation enqueue(WorkRequest request) {
                if (request.input == null ||
                    !request.input.values.get("teyra.transfer").contains("sample-upload"))
                    throw new IllegalArgumentException("no transfer descriptor");
                id = request.getId(); return new Operation();
            }
            public Operation cancelWorkById(UUID target) {
                if (!target.equals(id)) throw new IllegalArgumentException("wrong worker");
                id = null; return new Operation();
            }
            public static class Pending extends java.util.concurrent.CompletableFuture<WorkInfo>
                    implements ListenableFuture<WorkInfo> {
                public boolean isDone() {
                    if (super.isDone()) return true;
                    complete(new WorkInfo());
                    return false;
                }
                public WorkInfo get() {
                    if (!super.isDone()) throw new AssertionError("blocking future access");
                    return super.join();
                }
            }
            public ListenableFuture<WorkInfo> getWorkInfoById(UUID target) {
                if (!target.equals(id)) throw new IllegalArgumentException("wrong work ID");
                return new Pending();
            }
        }''',
}
