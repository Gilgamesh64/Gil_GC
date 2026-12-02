#pragma once

#include <stdlib.h>
#include <stdbool.h>

typedef void (*gc_finalizer_t)(void*);

void *gc_malloc(size_t size);
void *gc_calloc(size_t element_number, size_t element_size);
void *gc_realloc(void *ptr, size_t new_size);
bool gc_free(const void *ptr);

void gc_print_heap(void);

void gc_cycle(void);

void gc_debug_allocator(void);
void gc_debug_collector(void);
void gc_debug_finalizers(void);
void gc_debug_errors(void);
void gc_debug_all(void);

void gc_disable_interior_ptr(void);
void gc_disable_depth_ptr(void);

void gc_set_max_heap_size(size_t size);

bool gc_add_finalizer(void* ptr, gc_finalizer_t fn);
bool gc_add_dummy_finalizer(void* ptr);