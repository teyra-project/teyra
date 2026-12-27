"""Exercise Android scheduling, documents, contacts, location and transfers against the JDK's checked JNI table."""

import os
from pathlib import Path
import subprocess
import sys

from android_contacts_fixtures import TYPES as CONTACT_TYPES
from android_document_fixtures import TYPES as DOCUMENT_TYPES
from android_transfer_fixtures import TYPES as TRANSFER_TYPES
from android_location_fixtures import TYPES as LOCATION_TYPES, CONTEXT as LOCATION_CONTEXT
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SDK = ROOT / 'native' / 'sdk'
TYPES = {
    **TRANSFER_TYPES,
    **CONTACT_TYPES,
    **LOCATION_TYPES,
    'sample.AlarmReceiver': 'public class AlarmReceiver {}',
    'android.content.Context': '''
        public class Context {
            LOCATION_CONTEXT
            public ContentResolver getContentResolver() { throw new UnsupportedOperationException(); }
            private final android.app.AlarmManager alarms = new android.app.AlarmManager();
            public ClassLoader getClassLoader() { return getClass().getClassLoader(); }
            private final android.app.DownloadManager downloads = new android.app.DownloadManager();
            public Object getSystemService(String name) {
                if ("location".equals(name)) return locations;
                if ("download".equals(name)) return downloads;
                return "alarm".equals(name) ? alarms : null;
            }
            public int cursors() { return android.database.Cursor.open; }
            public void missingColumn(boolean missing) { android.database.Cursor.missingColumn = missing; }
            public void finish() { android.database.Cursor.status = 8; }
            public void finishWork() { androidx.work.WorkInfo.state = androidx.work.WorkInfo.State.SUCCEEDED; }
            public int count() { return alarms.active.size(); }
            public int deliverOnce() { return alarms.deliverOnce(); }
        }''',
    **DOCUMENT_TYPES,

    'android.app.PendingIntent': '''
        import android.content.*;
        public class PendingIntent {
            String key;
            public static PendingIntent getBroadcast(Context app, int code, Intent intent, int flags) {
                if (intent.target != sample.AlarmReceiver.class ||
                    !intent.action.startsWith("dev.teyra.background.dev.sample.") ||
                    (flags & 0x04000000) == 0) throw new AssertionError("wrong alarm target or flags");
                PendingIntent value = new PendingIntent();
                value.key = intent.action + "/" + code;
                return value;
            }
            public void cancel() {}
        }''',
    'android.app.AlarmManager': '''
        public class AlarmManager {
            public final java.util.Set<String> active = new java.util.HashSet<>();
            public void setInexactRepeating(int kind, long first, long interval, PendingIntent intent) {
                if (interval != 900000 && interval != 1800000) throw new AssertionError("interval");
                register(kind, first, interval, intent);
            }
            String once;
            public void setAndAllowWhileIdle(int kind, long first, PendingIntent intent) {
                register(kind, first, 60000, intent);
                once = intent.key;
            }
            public int deliverOnce() { return active.remove(once) ? 1 : 0; }
            private void register(int kind, long first, long gap, PendingIntent intent) {
                if (kind != 0 || Math.abs(first - System.currentTimeMillis() - gap) > 10000)
                    throw new AssertionError("unexpected realtime alarm timestamp");
                active.add(intent.key);
            }
            public void cancel(PendingIntent value) { active.remove(value.key); }
        }'''
}


def check(compiler, java, root):
    sources = []
    for qualified, source in TYPES.items():
        package, name = qualified.rsplit('.', 1)
        path = root / (name + '.java')
        path.write_text('package ' + package + ';\n' + source.replace('LOCATION_CONTEXT', LOCATION_CONTEXT), encoding='utf-8')
        sources.append(path)
    subprocess.run([java / 'bin/javac', '-d', root, *sources], check=True, timeout=60)
    provider = root / 'libalarm.dylib'
    jvm = java / 'lib/server'
    subprocess.run(['clang', '-std=c11', '-Wall', '-Werror', '-dynamiclib',
                    '-I', java / 'include', '-I', java / 'include/darwin',
                    HERE / 'android_background_vm.c', '-L', jvm, '-ljvm',
                    '-Wl,-rpath,' + str(jvm), '-o', provider], check=True, timeout=60)

    def load(path):
        return path.read_text(encoding='utf-8')

    # Only the scoped host API is needed. The remaining file contains
    # Android-only UI entry points and OS imports.
    jni = load(SDK / 'android_jni.te')
    jni = jni[:jni.index('export unsafe fn withActivity<')]
    # Exercise the native document port. The generated Activity's independent
    # asynchronous file-copy API requires the mobile host.
    docs = load(ROOT / 'std/system/documents/platform/native.android.te')
    docs = (docs[:docs.index('// The generated Activity owns the SAF result.')]
            + docs[docs.index('export fn nativeDocumentAdapter()'):])
    docs = docs.replace('@cfg(os == "android")', '@cfg(os == "macos")')
    docs = docs.replace('import {withEnvironment} from "native/android/Runtime";', '')


    files = {
        'documents': docs,
        'contacts': load(ROOT / 'std/system/contacts/android.te'),
        'contact_checks': load(HERE / 'android_contacts.inc'),
        'document_checks': load(HERE / 'android_documents.inc'),
        'location': load(ROOT / 'std/system/location/android.te'),
        'location_checks': load(HERE / 'android_location.inc'),
        'jni': jni,
        'internal': load(SDK / 'internal/android_jni.te'),
        'text': load(SDK / 'internal/text.te'),
        'bio': load(SDK / 'biometric_state.te'),
        'calls': load(SDK / 'android_jni_calls.te'),
        'background': load(ROOT / 'std/system/background/android.te'),
        'transfers': load(ROOT / 'std/system/transfers/native.te').replace(
            'os == "macos"', 'os == "ios"'
        ).replace('os == "android"', 'os == "macos"'),
        'transfer_checks': load(HERE / 'android_transfers.inc'),
        'alarm_test': load(HERE / 'android_background.inc')
    }
    paths = {
        'native/android/JNI': './jni', 'native/android/jni_calls': './calls',
        'native/internal/android': './internal', 'native/internal/text': './text',
        'native/common/biometric_state': './bio', 'provider': str(provider)
    }
    for name, source in files.items():
        for original, local in paths.items():
            source = source.replace('from "' + original + '"', 'from "' + local + '"')
        if name in ('background', 'location', 'contacts'):
            source = source.replace('@cfg(os == "android")', '@cfg(os == "macos")')
            source = source.replace('@cfg(os != "android")', '@cfg(os != "macos")')
        (root / (name + '.te')).write_text(source, encoding='utf-8')
    run = subprocess.run([compiler, 'test', 'alarm_test.te', '--memory-check', '--jobs', '1'],
                         cwd=root, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         timeout=180)
    print(run.stdout)
    run.check_returncode()
    if 'WARNING in native method' in run.stdout or 'JNI WARNING' in run.stdout:
        raise RuntimeError('checked JNI reported a warning')


if __name__ == '__main__':
    with TemporaryDirectory(prefix='teyra-alarm-') as work:
        check(Path(sys.argv[1]).resolve(), Path(os.environ['JAVA_HOME']).resolve(), Path(work).resolve())
