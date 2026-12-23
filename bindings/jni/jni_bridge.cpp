#include <jni.h>

#include "pluteus/c_api.h"

extern "C" JNIEXPORT jlong JNICALL
Java_pluteus_PluteusNative_emptyCatalogCount(JNIEnv*, jobject) {
    pluteus_repo_t* repo = nullptr;
    if (pluteus_repo_create(&repo) != PLUTEUS_OK) {
        return -1;
    }
    uint64_t count = 0;
    const pluteus_status_t status = pluteus_repo_count(repo, &count);
    pluteus_repo_destroy(repo);
    return status == PLUTEUS_OK ? static_cast<jlong>(count) : -1;
}
