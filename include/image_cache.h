#pragma once

#include <stdint.h>
#include <string.h>

namespace image_cache {
  // A content-addressed PNG has no decimal timestamp. After shortening, its
  // name consists of '/' followed by 20 hex digits and '.png'.
  inline bool isHashedPng(const char *path) {
    return strlen(path) == 25 && path[0] == '/' && strspn(path + 1, "0123456789abcdefABCDEF") == 20 &&
           !strcmp(path + 21, ".png");
  }

  inline bool protect(const char *path, const char *current, const char *candidate) {
    return !strcmp(path, current) || !strcmp(path, candidate) || !strcmp(path, "/logo.png") ||
           !strcmp(path, "/logo.bmp") || !strcmp(path, "/current.bmp") || !strcmp(path, "/last.bmp");
  }
} // namespace image_cache
