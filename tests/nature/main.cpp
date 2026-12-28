#include "test.hpp"

int main(int argc, char** argv) {
  namespace test = wind::nature::test;
  test::require(argc == 2, "Expected a nature suite name");
  const std::string_view name = argv[1];
  if (name == "wind") {
    test::wind();
  } else if (name == "meadow") {
    test::meadow();
  } else if (name == "surface") {
    test::surface();
  } else if (name == "bridge") {
    test::bridge();
  } else if (name == "replay") {
    test::replay();
  } else if (name == "water") {
    test::water();
  } else if (name == "lake") {
    test::lake();
#if __has_feature(address_sanitizer)
  } else if (name == "allocations") {
    test::allocations();
#endif
  } else {
    test::require(false, "Unknown nature suite");
  }
}
