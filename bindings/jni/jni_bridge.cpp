#include <jni.h>

#include "pluteus/c_api.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <string>

namespace {

void throw_catalog_error(JNIEnv *env, const char *operation,
                         pluteus_status_t status) {
  jclass exception_class = env->FindClass("pluteus/NativeCatalogException");
  if (!exception_class) {
    return;
  }

  char message[128];
  std::snprintf(message, sizeof(message), "%s failed (Pluteus status %d)",
                operation, status);
  env->ThrowNew(exception_class, message);
  env->DeleteLocalRef(exception_class);
}

void throw_out_of_memory(JNIEnv *env) {
  jclass exception_class = env->FindClass("java/lang/OutOfMemoryError");
  if (exception_class) {
    env->ThrowNew(exception_class, "Could not convert catalog text");
    env->DeleteLocalRef(exception_class);
  }
}

std::string utf8_from_java(JNIEnv *env, jstring value) {
  const jsize length = env->GetStringLength(value);
  const jchar *chars = env->GetStringChars(value, nullptr);
  if (!chars) {
    return {};
  }

  std::string result;
  try {
    result.reserve(static_cast<std::size_t>(length) * 3);
    for (jsize index = 0; index < length; ++index) {
      std::uint32_t code_point = chars[index];
      if (code_point >= 0xd800 && code_point <= 0xdbff && index + 1 < length &&
          chars[index + 1] >= 0xdc00 && chars[index + 1] <= 0xdfff) {
        code_point =
            0x10000 + ((code_point - 0xd800) << 10) + (chars[++index] - 0xdc00);
      } else if (code_point >= 0xd800 && code_point <= 0xdfff) {
        code_point = 0xfffd;
      }

      if (code_point <= 0x7f) {
        result.push_back(static_cast<char>(code_point));
      } else if (code_point <= 0x7ff) {
        result.push_back(static_cast<char>(0xc0 | (code_point >> 6)));
        result.push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
      } else if (code_point <= 0xffff) {
        result.push_back(static_cast<char>(0xe0 | (code_point >> 12)));
        result.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
      } else {
        result.push_back(static_cast<char>(0xf0 | (code_point >> 18)));
        result.push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f)));
        result.push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
      }
    }
  } catch (const std::bad_alloc &) {
    env->ReleaseStringChars(value, chars);
    throw_out_of_memory(env);
    return {};
  }
  env->ReleaseStringChars(value, chars);
  return result;
}

jstring java_from_utf8(JNIEnv *env, const char *value) {
  const std::size_t length = std::strlen(value);
  if (length > static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
    throw_out_of_memory(env);
    return nullptr;
  }

  auto utf16 = std::unique_ptr<jchar[]>(new (std::nothrow)
                                            jchar[length == 0 ? 1 : length]);
  if (!utf16) {
    throw_out_of_memory(env);
    return nullptr;
  }

  jsize utf16_length = 0;
  for (std::size_t index = 0; index < length;) {
    const auto lead = static_cast<unsigned char>(value[index]);
    std::uint32_t code_point = 0xfffd;
    std::size_t sequence_length = 1;
    if (lead <= 0x7f) {
      code_point = lead;
    } else if (lead >= 0xc2 && lead <= 0xdf && index + 1 < length) {
      const auto second = static_cast<unsigned char>(value[index + 1]);
      if ((second & 0xc0) == 0x80) {
        code_point = ((lead & 0x1f) << 6) | (second & 0x3f);
        sequence_length = 2;
      }
    } else if (lead >= 0xe0 && lead <= 0xef && index + 2 < length) {
      const auto second = static_cast<unsigned char>(value[index + 1]);
      const auto third = static_cast<unsigned char>(value[index + 2]);
      const bool valid_second = (second & 0xc0) == 0x80 &&
                                (lead != 0xe0 || second >= 0xa0) &&
                                (lead != 0xed || second <= 0x9f);
      if (valid_second && (third & 0xc0) == 0x80) {
        code_point =
            ((lead & 0x0f) << 12) | ((second & 0x3f) << 6) | (third & 0x3f);
        sequence_length = 3;
      }
    } else if (lead >= 0xf0 && lead <= 0xf4 && index + 3 < length) {
      const auto second = static_cast<unsigned char>(value[index + 1]);
      const auto third = static_cast<unsigned char>(value[index + 2]);
      const auto fourth = static_cast<unsigned char>(value[index + 3]);
      const bool valid_second = (second & 0xc0) == 0x80 &&
                                (lead != 0xf0 || second >= 0x90) &&
                                (lead != 0xf4 || second <= 0x8f);
      if (valid_second && (third & 0xc0) == 0x80 && (fourth & 0xc0) == 0x80) {
        code_point = ((lead & 0x07) << 18) | ((second & 0x3f) << 12) |
                     ((third & 0x3f) << 6) | (fourth & 0x3f);
        sequence_length = 4;
      }
    }
    index += sequence_length;

    if (code_point <= 0xffff) {
      utf16[utf16_length++] = static_cast<jchar>(code_point);
    } else {
      code_point -= 0x10000;
      utf16[utf16_length++] = static_cast<jchar>(0xd800 | (code_point >> 10));
      utf16[utf16_length++] = static_cast<jchar>(0xdc00 | (code_point & 0x3ff));
    }
  }
  return env->NewString(utf16.get(), utf16_length);
}

pluteus_repo_t *repo_from_handle(JNIEnv *env, jlong handle,
                                 const char *operation) {
  if (handle == 0) {
    throw_catalog_error(env, operation, PLUTEUS_INVALID_ARGUMENT);
    return nullptr;
  }
  return reinterpret_cast<pluteus_repo_t *>(
      static_cast<std::uintptr_t>(handle));
}

jobject make_summary(JNIEnv *env, const pluteus_item_summary_t &summary) {
  jclass item_class = env->FindClass("pluteus/NativeItemSummary");
  if (!item_class) {
    return nullptr;
  }
  const jmethodID constructor = env->GetMethodID(
      item_class, "<init>", "(JIILjava/lang/String;Ljava/lang/String;)V");
  if (!constructor) {
    env->DeleteLocalRef(item_class);
    return nullptr;
  }

  jstring title = java_from_utf8(env, summary.title);
  jstring creator = title ? java_from_utf8(env, summary.creator) : nullptr;
  jobject result = nullptr;
  if (title && creator) {
    result =
        env->NewObject(item_class, constructor, static_cast<jlong>(summary.id),
                       static_cast<jint>(summary.type),
                       static_cast<jint>(summary.release_year), title, creator);
  }
  if (title) {
    env->DeleteLocalRef(title);
  }
  if (creator) {
    env->DeleteLocalRef(creator);
  }
  env->DeleteLocalRef(item_class);
  return result;
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL Java_pluteus_PluteusNative_openCatalog(
    JNIEnv *env, jobject, jstring library_path) {
  if (!library_path) {
    throw_catalog_error(env, "open catalog", PLUTEUS_INVALID_ARGUMENT);
    return 0;
  }

  std::string path = utf8_from_java(env, library_path);
  if (env->ExceptionCheck()) {
    return 0;
  }
  if (path.empty() || path.find('\0') != std::string::npos) {
    throw_catalog_error(env, "open catalog", PLUTEUS_INVALID_ARGUMENT);
    return 0;
  }

  pluteus_repo_t *repo = nullptr;
  const pluteus_status_t status = pluteus_repo_open(path.c_str(), &repo);
  if (status != PLUTEUS_OK) {
    throw_catalog_error(env, "open catalog", status);
    return 0;
  }
  return static_cast<jlong>(reinterpret_cast<std::uintptr_t>(repo));
}

extern "C" JNIEXPORT void JNICALL
Java_pluteus_PluteusNative_closeCatalog(JNIEnv *, jobject, jlong handle) {
  pluteus_repo_destroy(
      reinterpret_cast<pluteus_repo_t *>(static_cast<std::uintptr_t>(handle)));
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_pluteus_PluteusNative_listItemSummaries(JNIEnv *env, jobject,
                                             jlong handle) {
  pluteus_repo_t *repo = repo_from_handle(env, handle, "read catalog");
  if (!repo) {
    return nullptr;
  }

  uint64_t count = 0;
  pluteus_status_t status = pluteus_repo_count(repo, &count);
  if (status != PLUTEUS_OK) {
    throw_catalog_error(env, "read catalog count", status);
    return nullptr;
  }
  if (count > static_cast<uint64_t>(std::numeric_limits<jsize>::max())) {
    throw_catalog_error(env, "read catalog items", PLUTEUS_OUT_OF_RANGE);
    return nullptr;
  }

  jclass item_class = env->FindClass("pluteus/NativeItemSummary");
  if (!item_class) {
    return nullptr;
  }
  jobjectArray items =
      env->NewObjectArray(static_cast<jsize>(count), item_class, nullptr);
  if (!items) {
    env->DeleteLocalRef(item_class);
    return nullptr;
  }

  for (uint64_t index = 0; index < count; ++index) {
    pluteus_item_summary_t summary{};
    status = pluteus_repo_summary_at(repo, index, &summary);
    if (status != PLUTEUS_OK) {
      throw_catalog_error(env, "read catalog item summary", status);
      env->DeleteLocalRef(items);
      env->DeleteLocalRef(item_class);
      return nullptr;
    }
    jobject item = make_summary(env, summary);
    if (!item || env->ExceptionCheck()) {
      if (item) {
        env->DeleteLocalRef(item);
      }
      env->DeleteLocalRef(items);
      env->DeleteLocalRef(item_class);
      return nullptr;
    }
    env->SetObjectArrayElement(items, static_cast<jsize>(index), item);
    env->DeleteLocalRef(item);
    if (env->ExceptionCheck()) {
      env->DeleteLocalRef(items);
      env->DeleteLocalRef(item_class);
      return nullptr;
    }
  }
  env->DeleteLocalRef(item_class);
  return items;
}

extern "C" JNIEXPORT jobject JNICALL Java_pluteus_PluteusNative_getItem(
    JNIEnv *env, jobject, jlong handle, jlong item_id) {
  pluteus_repo_t *repo = repo_from_handle(env, handle, "read catalog item");
  if (!repo) {
    return nullptr;
  }

  pluteus_item_view_t item{};
  const pluteus_status_t status =
      pluteus_repo_get(repo, static_cast<uint64_t>(item_id), &item);
  if (status != PLUTEUS_OK) {
    throw_catalog_error(env, "read catalog item", status);
    return nullptr;
  }

  jclass item_class = env->FindClass("pluteus/NativeCatalogItem");
  if (!item_class) {
    return nullptr;
  }
  const jmethodID constructor =
      env->GetMethodID(item_class, "<init>",
                       "(JIILjava/lang/String;Ljava/lang/String;Ljava/lang/"
                       "String;Ljava/lang/String;)V");
  if (!constructor) {
    env->DeleteLocalRef(item_class);
    return nullptr;
  }

  jstring title = java_from_utf8(env, item.title);
  jstring creator = title ? java_from_utf8(env, item.creator) : nullptr;
  jstring external_id =
      creator ? java_from_utf8(env, item.external_id) : nullptr;
  jstring notes = external_id ? java_from_utf8(env, item.notes) : nullptr;
  jobject result = nullptr;
  if (title && creator && external_id && notes) {
    result = env->NewObject(
        item_class, constructor, static_cast<jlong>(item.id),
        static_cast<jint>(item.type), static_cast<jint>(item.release_year),
        title, creator, external_id, notes);
  }
  if (title) {
    env->DeleteLocalRef(title);
  }
  if (creator) {
    env->DeleteLocalRef(creator);
  }
  if (external_id) {
    env->DeleteLocalRef(external_id);
  }
  if (notes) {
    env->DeleteLocalRef(notes);
  }
  env->DeleteLocalRef(item_class);
  return result;
}
