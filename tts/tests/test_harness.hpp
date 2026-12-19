#pragma once

// Minimal test harness, so the tests have no dependencies to cross-compile.

#include <sstream>
#include <string>
#include <vector>

namespace test {

struct Case {
  const char* name;
  void (*fn)();
};

std::vector<Case>& registry();
void fail(const char* file, int line, const char* expression, const std::string& detail);

struct Registrar {
  Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

}  // namespace test

#define TEST(name)                                       \
  static void name##_body();                             \
  static test::Registrar name##_registrar(#name, name##_body); \
  static void name##_body()

#define CHECK(expression)                                          \
  do {                                                             \
    if (!(expression)) test::fail(__FILE__, __LINE__, #expression, ""); \
  } while (0)

#define CHECK_EQ(actual, expected)                                         \
  do {                                                                     \
    /* Copies, not references: actual may point into a temporary. */       \
    const auto checkActual_ = (actual);                                    \
    const auto checkExpected_ = (expected);                                \
    if (!(checkActual_ == checkExpected_)) {                               \
      std::ostringstream checkStream_;                                     \
      checkStream_ << "got [" << checkActual_ << "] expected [" << checkExpected_ << "]"; \
      test::fail(__FILE__, __LINE__, #actual " == " #expected, checkStream_.str()); \
    }                                                                      \
  } while (0)
