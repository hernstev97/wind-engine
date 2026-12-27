#pragma once

#include <atomic>
#include <new>
#if __has_feature(address_sanitizer)
#include <sanitizer/allocator_interface.h>
#endif

namespace {
std::atomic_size_t calls{};
}

#if !__has_feature(address_sanitizer)
// Count direct heap calls from the executable and its static archives in Release.
// The independent ASan hook below additionally covers shared-library allocations.
// Keep linker-specific names in symbol labels, outside the C++ identifier space.
extern "C" {
void* real_malloc(std::size_t n) asm("__real_malloc");
void* count_malloc(std::size_t n) asm("__wrap_malloc");
void* count_malloc(std::size_t n) {
  ++calls;
  return real_malloc(n);
}

void* real_calloc(std::size_t n, std::size_t size) asm("__real_calloc");
void* count_calloc(std::size_t n, std::size_t size) asm("__wrap_calloc");
void* count_calloc(std::size_t n, std::size_t size) {
  ++calls;
  return real_calloc(n, size);
}

void* real_realloc(void* p, std::size_t n) asm("__real_realloc");
void* count_realloc(void* p, std::size_t n) asm("__wrap_realloc");
void* count_realloc(void* p, std::size_t n) {
  ++calls;
  return real_realloc(p, n);
}

void* real_aligned_alloc(std::size_t alignment, std::size_t n) asm("__real_aligned_alloc");
void* count_aligned_alloc(std::size_t alignment, std::size_t n) asm("__wrap_aligned_alloc");
void* count_aligned_alloc(std::size_t alignment, std::size_t n) {
  ++calls;
  return real_aligned_alloc(alignment, n);
}

int real_memalign(void** ptr, std::size_t alignment, std::size_t n) asm("__real_posix_memalign");
int count_memalign(void** ptr, std::size_t alignment, std::size_t n) asm("__wrap_posix_memalign");
int count_memalign(void** ptr, std::size_t alignment, std::size_t n) {
  ++calls;
  return real_memalign(ptr, alignment, n);
}

void* real_allocate(std::size_t n) asm("__real__Znwm");
void* count_allocate(std::size_t n) asm("__wrap__Znwm");
void* count_allocate(std::size_t n) {
  ++calls;
  return real_allocate(n);
}

void* real_array(std::size_t n) asm("__real__Znam");
void* count_array(std::size_t n) asm("__wrap__Znam");
void* count_array(std::size_t n) {
  ++calls;
  return real_array(n);
}

void* real_aligned(std::size_t n, std::align_val_t alignment) asm("__real__ZnwmSt11align_val_t");
void* count_aligned(std::size_t n, std::align_val_t alignment) asm("__wrap__ZnwmSt11align_val_t");
void* count_aligned(std::size_t n, std::align_val_t alignment) {
  ++calls;
  return real_aligned(n, alignment);
}

void* real_aligned_array(std::size_t n,
                         std::align_val_t alignment) asm("__real__ZnamSt11align_val_t");
void* count_aligned_array(std::size_t n,
                          std::align_val_t alignment) asm("__wrap__ZnamSt11align_val_t");
void* count_aligned_array(std::size_t n, std::align_val_t alignment) {
  ++calls;
  return real_aligned_array(n, alignment);
}
}
#endif
