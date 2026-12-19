#include <cstdio>
#include <cstring>

#include "test_harness.hpp"

namespace test {
namespace {
int failuresInCase = 0;
}

std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

void fail(const char* file, int line, const char* expression, const std::string& detail) {
  ++failuresInCase;
  const char* slash = std::strrchr(file, '/');
  const char* backslash = std::strrchr(file, '\\');
  const char* base = backslash > slash ? backslash + 1 : (slash ? slash + 1 : file);
  std::printf("    %s:%d: %s %s\n", base, line, expression, detail.c_str());
}

}  // namespace test

int main(int argc, char** argv) {
  const char* filter = argc > 1 ? argv[1] : nullptr;
  int ran = 0;
  int failed = 0;
  for (const test::Case& testCase : test::registry()) {
    if (filter && !std::strstr(testCase.name, filter)) continue;
    test::failuresInCase = 0;
    testCase.fn();
    ++ran;
    if (test::failuresInCase > 0) {
      ++failed;
      std::printf("FAIL %s\n", testCase.name);
    }
  }
  std::printf("%d tests, %d passed, %d failed\n", ran, ran - failed, failed);
  return failed == 0 ? 0 : 1;
}
