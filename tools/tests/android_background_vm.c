// Load the fixture receiver in a real JVM so JNI argument layouts and
// exception checks are exercised on the host without an Android device.
#include <jni.h>
#include <stdint.h>
#include <stdio.h>

static JavaVM *vm;
static JNIEnv *env;
static jobject context;

void *teyra_alarm_environment(void) {
    JavaVMOption options[] = {
        { .optionString = "-Djava.class.path=." },
        { .optionString = "-Xcheck:jni" },
        { .optionString = "-Xmx64m" },
        { .optionString = "-XX:-UsePerfData" }
    };
    JavaVMInitArgs args = {
        .version = JNI_VERSION_1_8,
        .nOptions = sizeof(options) / sizeof(options[0]),
        .options = options,
        .ignoreUnrecognized = JNI_FALSE
    };
    if (JNI_CreateJavaVM(&vm, (void **)&env, &args) != JNI_OK) return NULL;
    return env;
}

void *teyra_alarm_context(void) {
    jclass type = (*env)->FindClass(env, "android/content/Context");
    if (!type) return NULL;
    jmethodID init = (*env)->GetMethodID(env, type, "<init>", "()V");
    if (!init) return NULL;
    context = (*env)->NewObject(env, type, init);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        return NULL;
    }
    (*env)->DeleteLocalRef(env, type);
    return context;
}

static int32_t query(const char *name) {
    jclass type = (*env)->GetObjectClass(env, context);
    if (!type) return -1;
    jmethodID count = (*env)->GetMethodID(env, type, name, "()I");
    if (!count) return -1;
    jint result = (*env)->CallIntMethod(env, context, count);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        return -1;
    }
    (*env)->DeleteLocalRef(env, type);
    return result;
}

int32_t teyra_alarm_count(void) { return query("count"); }
int32_t teyra_alarm_fire_once(void) { return query("deliverOnce"); }

void teyra_alarm_stop(void) {
    if (context) (*env)->DeleteLocalRef(env, context);
    (*vm)->DestroyJavaVM(vm);
}
