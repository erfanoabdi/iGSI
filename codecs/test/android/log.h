// Host stand-in for pipeline_test.cpp.
#pragma once
#include <cstdio>
#define ANDROID_LOG_INFO 4
#define ANDROID_LOG_WARN 5
#define __android_log_print(prio, tag, ...) \
    (fprintf(stderr, "  [%s] ", tag), fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
