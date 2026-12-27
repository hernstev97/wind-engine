#include "test.hpp"

int main(int argc, char** argv) {
  namespace test = wind::placement::test;
  test::require(argc == 2, "Expected a placement test name");
  const std::string_view name = argv[1];
  if (name == "path") {
    test::path();
  } else if (name == "props") {
    test::props();
  } else if (name == "bridge") {
    test::bridge();
  } else if (name == "rest") {
    test::rest();
  } else if (name == "dump" || name == "changed") {
    test::dump(name == "changed");
#if __has_feature(address_sanitizer)
  } else if (name == "allocations") {
    test::allocations();
#endif
  } else {
    test::require(false, "Unknown placement suite");
  }
}
