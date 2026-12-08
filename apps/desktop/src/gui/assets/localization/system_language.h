/*
 * @Author: DI JUNKUN
 * @Date: 2026-10-27
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#ifndef _SYSTEM_LANGUAGE_H_
#define _SYSTEM_LANGUAGE_H_

#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <Windows.h>
#elif defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#endif

namespace crossdesk {
namespace localization {

inline constexpr int kSystemLanguage = 12;
inline constexpr int kHebrewLanguage = 11;
inline constexpr int kSpanishLanguage = 8;
inline constexpr int kEnglishLanguage = 1;

// Torobyte Remote: Spanish is always the default language; English is optional.
// Chinese and other languages are disabled completely.
inline int MatchLanguage(std::string tag) {
  for (char& c : tag) {
    if (c == '_') c = '-';
    else if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  }
  tag = tag.substr(0, tag.find_first_of(".@"));
  const auto base = tag.substr(0, tag.find('-'));
  if (base == "es") return kSpanishLanguage;
  if (base == "en") return kEnglishLanguage;
  return kSpanishLanguage;
}

inline int MatchPreferredLanguages(const std::vector<std::string>&) {
  return kSpanishLanguage;
}

inline int DetectSystemLanguage() {
  return kSpanishLanguage;
}

inline int SystemLanguage() {
  return kSpanishLanguage;
}

}  // namespace localization
}  // namespace crossdesk

#endif
