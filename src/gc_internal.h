#pragma once

#include <stdbool.h>
#include <stdio.h>

extern bool gc_debug_allocator_enabled;
extern bool gc_debug_collector_enabled;
extern bool gc_debug_finalizers_enabled;
extern bool gc_debug_errors_enabled;

#define GC_LOG_ALLOC(...) \
    do { \
        if (gc_debug_allocator_enabled) { \
            printf("[GC Allocator] " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

#define GC_INSPECT_BLOCK_ALLOCATOR(block) \
    do { \
        if (gc_debug_allocator_enabled) \
            print_block(block); \
    } while (0)

#define GC_LOG_COLLECTOR(...) \
    do { \
        if (gc_debug_collector_enabled) { \
            printf("[GC Collector] " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

#define GC_INSPECT_BLOCK_COLLECTOR(block) \
    do { \
        if (gc_debug_collector_enabled) \
            print_block(block); \
    } while (0)

#define GC_LOG_FINALIZER(...) \
    do { \
        if (gc_debug_finalizers_enabled) { \
            printf("[GC Finalizer] " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

#define GC_INSPECT_BLOCK_FINALIZER(block) \
    do { \
        if (gc_debug_finalizers_enabled) \
            print_block(block); \
    } while (0)

#define GC_LOG_ERROR(...) \
    do { \
        if (gc_debug_errors_enabled) { \
            printf("[GC Error] " __VA_ARGS__); \
            printf("\n"); \
        } \
    } while (0)

#define GC_INSPECT_BLOCK_ERROR(block) \
    do { \
        if (gc_debug_errors_enabled) \
            print_block(block); \
    } while (0)
