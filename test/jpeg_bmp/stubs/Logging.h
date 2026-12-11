#pragma once
#include <cstdio>

// Errors to stderr (a failed conversion says why in the test's output); the rest is quiet.
#define LOG_ERR(tag, ...) \
  (std::fprintf(stderr, "[ERR] [%s] ", tag), std::fprintf(stderr, __VA_ARGS__), std::fputc('\n', stderr))
#define LOG_DBG(tag, ...) ((void)0)
#define LOG_INF(tag, ...) ((void)0)
