/*
 * The JNI layer between the native Java code and the Node.js bridge.
 */

#include <jni.h>
#include <cstdlib>
#include <cstring>
#include <pthread.h>
#include <string>
#include <unistd.h>
#include <vector>
#include <android/log.h>

#include "node.h"
#include "bridge.h"

const char* AdbTag = "NodeJS-Engine";

// Forward declaration.
int startRedirectingStdoutStderr();

// Cache the variables for the thread running node to call into Java.
// Node calls back only on this thread, so the JNIEnv and local reference stay valid while it runs.
JNIEnv* cacheEnvPointer = nullptr;
jobject cacheClassObject = nullptr;
jmethodID cacheReceiveMethod = nullptr;

void receiveMessageFromNode(const char* channelName, const char* channelMessage)
{
    auto env = cacheEnvPointer;
    if (!env || !cacheClassObject || !cacheReceiveMethod)
        return;

    auto javaChannel = env->NewStringUTF(channelName);
    auto javaMessage = env->NewStringUTF(channelMessage);
    if (javaChannel && javaMessage)
        env->CallVoidMethod(cacheClassObject, cacheReceiveMethod, javaChannel, javaMessage);

    // Clear any Java exception, otherwise it stays pending while Node keeps running.
    if (env->ExceptionCheck())
    {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }

    // Release the JNI references.
    env->DeleteLocalRef(javaChannel);
    env->DeleteLocalRef(javaMessage);
}

extern "C" JNIEXPORT void JNICALL
Java_io_github_rockinchaos_capacitor_nodejs_NodeProcess_nativeSend(
    JNIEnv* env,
    jobject /* this */,
    jstring channelName,
    jstring channelMessage)
{
    const char* nativeChannel = env->GetStringUTFChars(channelName, nullptr);
    const char* nativeMessage = env->GetStringUTFChars(channelMessage, nullptr);

    SendMessageToNode(nativeChannel, nativeMessage);

    // Release the JNI references.
    env->ReleaseStringUTFChars(channelName, nativeChannel);
    env->ReleaseStringUTFChars(channelMessage, nativeMessage);
}

// Node's libUV requires all arguments being on contiguous memory.
extern "C" jint JNICALL
Java_io_github_rockinchaos_capacitor_nodejs_NodeProcess_nativeStart(
    JNIEnv* env,
    jobject object /* this */,
    jobjectArray arguments,
    jobjectArray environmentVariables,
    jboolean redirectOutputToLogcat)
{
    auto environmentVariablesCount = env->GetArrayLength(environmentVariables);
    for (int i = 0; i < environmentVariablesCount; i++) {
        auto environmentVariablePair = (jobjectArray)env->GetObjectArrayElement(environmentVariables, i);
        auto environmentVariablePairSize = env->GetArrayLength(environmentVariablePair);
        if (environmentVariablePairSize != 2) {
            env->DeleteLocalRef(environmentVariablePair);
            continue;
        }

        auto key = (jstring)env->GetObjectArrayElement(environmentVariablePair, 0);
        auto value = (jstring)env->GetObjectArrayElement(environmentVariablePair, 1);

        // Node's libuv requires all arguments being on contiguous memory.
        const char* keyContents = env->GetStringUTFChars(key, nullptr);
        const char* valueContents = env->GetStringUTFChars(value, nullptr);

        setenv(keyContents, valueContents, 1);

        env->ReleaseStringUTFChars(key, keyContents);
        env->ReleaseStringUTFChars(value, valueContents);

        env->DeleteLocalRef(key);
        env->DeleteLocalRef(value);
        env->DeleteLocalRef(environmentVariablePair);
    }

    // argc
    auto argumentCount = env->GetArrayLength(arguments);

    // Compute byte size need for all arguments in contiguous memory.
    size_t argumentsSize = 0;
    for (int i = 0; i < argumentCount; i++)
    {
        auto arg = (jstring)env->GetObjectArrayElement(arguments, i);
        const char* argContents = env->GetStringUTFChars(arg, nullptr);

        argumentsSize += strlen(argContents);
        argumentsSize++; // for '\0'

        // Release the JNI references.
        env->ReleaseStringUTFChars(arg, argContents);
        env->DeleteLocalRef(arg);
    }

    // Stores arguments in contiguous memory.
    std::vector<char> argsBuffer(argumentsSize);

    // argv to pass into node.
    std::vector<char*> argv(argumentCount);

    // To iterate through the expected start position of each argument in argsBuffer.
    char* currentArgsPosition = argsBuffer.data();

    // Populate the argsBuffer and argv.
    for (int i = 0; i < argumentCount; i++)
    {
        auto arg = (jstring)env->GetObjectArrayElement(arguments, i);
        const char* currentArgument = env->GetStringUTFChars(arg, nullptr);

        // Copy current argument to its expected position in argsBuffer
        strncpy(currentArgsPosition, currentArgument, strlen(currentArgument));

        // Release the JNI references.
        env->ReleaseStringUTFChars(arg, currentArgument);
        env->DeleteLocalRef(arg);

        // Save current argument start position in argv
        argv[i] = currentArgsPosition;

        // Increment to the next argument's expected position.
        currentArgsPosition += strlen(currentArgsPosition) + 1;
    }

    if (redirectOutputToLogcat == true)
    {
        // Start threads to show stdout and stderr in logcat.
        if (startRedirectingStdoutStderr() == -1)
            __android_log_write(ANDROID_LOG_ERROR, AdbTag, "Couldn't start redirecting stdout and stderr to logcat.");
    }

    auto javaClass = env->GetObjectClass(object);
    cacheReceiveMethod = env->GetMethodID(javaClass, "nativeReceive", "(Ljava/lang/String;Ljava/lang/String;)V");
    env->DeleteLocalRef(javaClass);
    if (!cacheReceiveMethod)
        return -1;

    cacheEnvPointer = env;
    cacheClassObject = object;
    RegisterCallback(&receiveMessageFromNode);

    // Start node, with argc and argv.
    auto exitCode = node::Start(argumentCount, argv.data());

    RegisterCallback(nullptr);
    cacheEnvPointer = nullptr;
    cacheClassObject = nullptr;
    cacheReceiveMethod = nullptr;

    return jint(exitCode);
}

// Start threads to redirect stdout and stderr to logcat.
int stdoutPipe[2];
int stderrPipe[2];
pthread_t stdoutThread;
pthread_t stderrThread;

void* stderrThreadFunc(void*)
{
    ssize_t redirectSize;
    char buf[2048];
    while ((redirectSize = read(stderrPipe[0], buf, sizeof buf - 1)) > 0)
    {
        // __android_log will add a new line anyway.
        if (buf[redirectSize - 1] == '\n')
            --redirectSize;
        buf[redirectSize] = 0;
        __android_log_write(ANDROID_LOG_ERROR, AdbTag, buf);
    }
    return nullptr;
}

void* stdoutThreadFunc(void*)
{
    ssize_t redirectSize;
    char buf[2048];
    while ((redirectSize = read(stdoutPipe[0], buf, sizeof buf - 1)) > 0)
    {
        // __android_log will add a new line anyway.
        if (buf[redirectSize - 1] == '\n')
            --redirectSize;
        buf[redirectSize] = 0;
        __android_log_write(ANDROID_LOG_INFO, AdbTag, buf);
    }
    return nullptr;
}

int startRedirectingStdoutStderr()
{
    // Set stdout as unbuffered.
    setvbuf(stdout, nullptr, _IONBF, 0);
    pipe(stdoutPipe);
    dup2(stdoutPipe[1], STDOUT_FILENO);

    // Set stderr as unbuffered.
    setvbuf(stderr, nullptr, _IONBF, 0);
    pipe(stderrPipe);
    dup2(stderrPipe[1], STDERR_FILENO);

    if (pthread_create(&stdoutThread, nullptr, stdoutThreadFunc, nullptr) != 0)
        return -1;
    pthread_detach(stdoutThread);

    if (pthread_create(&stderrThread, nullptr, stderrThreadFunc, nullptr) != 0)
        return -1;
    pthread_detach(stderrThread);

    return 0;
}
