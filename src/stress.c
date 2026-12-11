#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdbool.h>
#include "gc.h"

#define LARGE_SIZE (1024 * 1024 * 10) // 10 MB
#define HUGE_SIZE  (1024 * 1024 * 32) // 32 MB
#define SMALL_COUNT 100
#define MIXED_COUNT 500
#define GRAPH_COUNT 128

// ---------- Test Helpers ----------
void separator(const char *name) {
    printf("\n================ %s ================\n", name);
}

void flush_stdin(void) {
    int ch;
    while ((ch = getchar()) != '\n' && ch != EOF) {
        /* discard */
    }
}

// ---------- Existing Tests ----------
void test_basic() {
    separator("Basic Allocation");
    int *a = (int *)gc_malloc(sizeof(int));
    if (a) *a = 42;
    gc_cycle();
    separator("Basic Allocation exit scope");
}

void test_large_alloc() {
    separator("Large Allocation");
    char *buf = (char *)gc_malloc(LARGE_SIZE);
    if (buf) memset(buf, 'A', LARGE_SIZE);
    gc_cycle();
    separator("Large Allocation exit scope");
}

void test_many_small() {
    separator("Many Small Allocations");
    void *ptrs[SMALL_COUNT];
    for (int i = 0; i < SMALL_COUNT; i++) {
        ptrs[i] = gc_malloc(16);
    }
    gc_cycle();
    separator("Many small allocations exit scope");
}

void test_dangling() {
    separator("Dangling References");
    int *a = (int *)gc_malloc(sizeof(int));
    if (a) *a = 99;
    a = NULL;
    gc_cycle();
    separator("Dangling object should be freed");
}

typedef struct Node {
    int value;
    struct Node *next;
} Node;

void test_linked_list() {
    separator("Linked List");
    Node *head = NULL;
    for (int i = 0; i < SMALL_COUNT; i++) {
        Node *n = (Node *)gc_malloc(sizeof(Node));
        if (n) {
            n->value = i;
            n->next = head;
            head = n;
        }
    }
    gc_cycle();
    separator("Linked list out of scope");
}

typedef struct Cycle {
    int id;
    struct Cycle *other;
} Cycle;

void test_cycle() {
    separator("Cyclic References");
    Cycle *a = (Cycle *)gc_malloc(sizeof(Cycle));
    Cycle *b = (Cycle *)gc_malloc(sizeof(Cycle));
    if (a && b) {
        a->id = 1;
        b->id = 2;
        a->other = b;
        b->other = a;
    }

    a = NULL;
    // b = NULL; // intentionally left non-NULL on stack to test cycle reachability

    gc_cycle();
    separator("Cycle goes out of scope");
}

void test_interior_pointer() {
    separator("Interior Pointer");
    char *buf = (char *)gc_malloc(100);
    if (buf) strcpy(buf, "Hello GC");

    buf++;
    gc_cycle();
    buf = NULL;
    separator("Interior pointer goes out of scope");
}

void test_stack_roots() {
    separator("Stack Roots");
    int *a = (int *)gc_malloc(sizeof(int));
    if (a) *a = 123;

    gc_cycle();
    separator("Stack roots goes out of scope");
}

void test_overwrite() {
    separator("Overwrite Pointer");
    int *a = (int *)gc_malloc(sizeof(int));
    if (a) *a = 5;

    a = (int *)gc_malloc(sizeof(int));
    if (a) *a = 10;

    gc_cycle();
    if (a) printf("Only latest allocation should remain: %d\n", *a);
    separator("Overwritten pointer goes out of scope");
}

void test_fragmentation() {
    separator("Fragmentation Stress");
    void *ptrs[MIXED_COUNT];

    for (int i = 0; i < MIXED_COUNT; i++) {
        size_t size = (i % 128) + 1;
        ptrs[i] = gc_malloc(size);
        if (ptrs[i]) memset(ptrs[i], (unsigned char)i, size);
    }

    for (int i = 0; i < MIXED_COUNT; i += 2) {
        ptrs[i] = NULL;
    }

    gc_cycle();
    separator("Fragmented memory goes out of scope");
}

void test_repeated_gc() {
    separator("Repeated GC");
    for (int i = 0; i < 100; i++) {
        void *p = gc_malloc(64);
        (void)p;
        gc_cycle();
    }
    printf("Repeated GC cycles done\n");
    separator("Going out of scope");
}

void recursive_alloc(int depth) {
    if (depth == 0) return;
    int *a = (int *)gc_malloc(sizeof(int));
    if (a) *a = depth;
    recursive_alloc(depth - 1);
    if (a && *a == -1) printf("Impossible\n");
}

void test_deep_stack() {
    separator("Deep Stack");
    recursive_alloc(10000);
    gc_cycle();
}

void test_false_pointers() {
    separator("False Pointers");
    uintptr_t *fake = (uintptr_t *)gc_malloc(sizeof(uintptr_t) * 100);

    if (fake) {
        for (int i = 0; i < 100; i++) {
            fake[i] = (uintptr_t)rand();
        }
    }

    gc_cycle();
    printf("False pointers going out of scope\n");
}

void test_alignment() {
    separator("Alignment");
    char *a = (char *)gc_malloc(3);
    char *b = (char *)gc_malloc(5);
    char *c = (char *)gc_malloc(7);

    if (a) a[0] = 'A';
    if (b) b[0] = 'B';
    if (c) c[0] = 'C';

    gc_cycle();
    separator("Alignment test goes out of scope");
}

void test_massive() {
    separator("Massive Allocation");
    for (int i = 0; i < 2000; i++) {
        void *p = gc_malloc(2048 * 2048 * 2);
        if (p) memset(p, i, 4096);
    }
    gc_cycle();
    separator("Massive allocation goes out of scope");
}

// ---------- Additional Tests ----------
void test_zero_and_tiny_allocs() {
    separator("Zero and Tiny Allocations");
    void *z1 = gc_malloc(0);
    void *z2 = gc_malloc(0);
    char *b1 = (char *)gc_malloc(1);
    char *b2 = (char *)gc_malloc(2);
    if (b1) *b1 = 'x';
    if (b2) { b2[0] = 'y'; b2[1] = 'z'; }
    printf("Zero/tiny pointers: %p, %p, %p, %p\n", z1, z2, (void *)b1, (void *)b2);
    gc_cycle();

    z1 = NULL;
    b1 = NULL;
    gc_cycle();
    separator("Zero and tiny allocations exit scope");
}

void test_self_cycle() {
    separator("Self-Referencing Cycle");
    Cycle *self = (Cycle *)gc_malloc(sizeof(Cycle));
    if (self) {
        self->id = 777;
        self->other = self;
    }
    gc_cycle();

    self = NULL;
    gc_cycle();
    printf("Self cycle should now be collected\n");
    separator("Self cycle exit scope");
}

void test_long_cycle_chain() {
    separator("Long Cycle Chain (50 nodes)");
    const int N = 50;
    Cycle *nodes[50];
    for (int i = 0; i < N; i++) {
        nodes[i] = (Cycle *)gc_malloc(sizeof(Cycle));
        if (nodes[i]) nodes[i]->id = i;
    }
    for (int i = 0; i < N; i++) {
        if (nodes[i]) {
            nodes[i]->other = nodes[(i + 1) % N];
        }
    }
    gc_cycle();

    for (int i = 0; i < N; i++) {
        nodes[i] = NULL;
    }
    gc_cycle();
    separator("Long cycle chain exit scope");
}

typedef struct TreeNode {
    int val;
    struct TreeNode *left;
    struct TreeNode *right;
} TreeNode;

TreeNode *build_tree(int depth, int *counter) {
    if (depth <= 0) return NULL;
    TreeNode *n = (TreeNode *)gc_malloc(sizeof(TreeNode));
    if (!n) return NULL;
    n->val = (*counter)++;
    n->left = build_tree(depth - 1, counter);
    n->right = build_tree(depth - 1, counter);
    return n;
}

void test_binary_tree() {
    separator("Binary Tree (depth 8)");
    int count = 0;
    TreeNode *root = build_tree(8, &count);
    printf("Built tree with %d nodes (root=%p)\n", count, (void *)root);
    gc_cycle();

    /* Drop right subtree, keep left */
    if (root) {
        root->right = NULL;
    }
    gc_cycle();

    root = NULL;
    gc_cycle();
    separator("Binary tree exit scope");
}

typedef struct DNode {
    int id;
    struct DNode *prev;
    struct DNode *next;
} DNode;

void test_doubly_linked_list() {
    separator("Doubly Linked List");
    DNode *head = NULL;
    DNode *tail = NULL;

    for (int i = 0; i < 64; i++) {
        DNode *n = (DNode *)gc_malloc(sizeof(DNode));
        if (!n) continue;
        n->id = i;
        n->prev = tail;
        n->next = NULL;
        if (tail) tail->next = n;
        else head = n;
        tail = n;
    }
    (void)head;
    gc_cycle();

    tail = NULL;
    gc_cycle();
    separator("Doubly linked list exit scope");
}

void test_heap_ptr_array() {
    separator("Heap Array of Heap Pointers");
    int **table = (int **)gc_malloc(sizeof(int *) * GRAPH_COUNT);
    if (table) {
        for (int i = 0; i < GRAPH_COUNT; i++) {
            table[i] = (int *)gc_malloc(sizeof(int));
            if (table[i]) *table[i] = i * 10;
        }
        gc_cycle();

        /* Detach half of the inner objects */
        for (int i = 0; i < GRAPH_COUNT; i += 2) {
            table[i] = NULL;
        }
        gc_cycle();
    }
    table = NULL;
    gc_cycle();
    separator("Heap pointer array exit scope");
}

static void *g_static_root = NULL;
static char *g_static_buf = NULL;

void test_static_globals() {
    separator("Static / Global Roots");
    g_static_root = gc_malloc(128);
    if (g_static_root) memset(g_static_root, 0x5A, 128);

    g_static_buf = (char *)gc_malloc(256);
    if (g_static_buf) snprintf(g_static_buf, 256, "Persistent static root string");

    gc_cycle();
    printf("Static root still alive: %p, msg: %s\n",
           g_static_root, g_static_buf ? g_static_buf : "(null)");

    /* Clear static roots so subsequent tests can reclaim them */
    g_static_root = NULL;
    g_static_buf = NULL;
    gc_cycle();
    separator("Static roots cleared");
}

void test_unaligned_interior_offsets() {
    separator("Unaligned & End-Boundary Interior Pointers");
    char *block = (char *)gc_malloc(64);
    if (block) {
        memset(block, 'K', 63);
        block[63] = '\0';
    }

    char *p_plus_1 = block ? (block + 1) : NULL;
    char *p_plus_7 = block ? (block + 7) : NULL;
    char *p_end    = block ? (block + 63) : NULL;
    (void)p_plus_1;
    (void)p_plus_7;
    (void)p_end;
    gc_cycle();

    block = NULL;
    p_plus_1 = NULL;
    p_plus_7 = NULL;
    p_end = NULL;
    gc_cycle();
    separator("Interior pointers cleared");
}

void test_interleaved_survival() {
    separator("Interleaved Live and Dead Objects");
    void *keep[50];
    for (int i = 0; i < 50; i++) {
        void *temp = gc_malloc(32 + (i * 8));
        if (temp) memset(temp, 0xEE, 32 + (i * 8));
        (void)temp;

        keep[i] = gc_malloc(24);
        if (keep[i]) memset(keep[i], i, 24);
    }
    gc_cycle();

    for (int i = 0; i < 50; i++) {
        keep[i] = NULL;
    }
    gc_cycle();
    separator("Interleaved survival exit scope");
}

void test_churn_with_live_anchor() {
    separator("Allocation Churn With Live Anchor");
    char *anchor = (char *)gc_malloc(1024);
    if (anchor) strcpy(anchor, "ANCHOR_ALIVE");

    for (int round = 0; round < 500; round++) {
        size_t sz = ((size_t)round % 512) + 16;
        char *ephemeral = (char *)gc_malloc(sz);
        if (ephemeral) {
            ephemeral[0] = (char)round;
            ephemeral[sz - 1] = (char)(round ^ 0xFF);
        }
        if (round % 50 == 0) {
            gc_cycle();
        }
    }

    if (anchor) printf("Anchor after churn: %s\n", anchor);
    gc_cycle();
    separator("Churn with anchor exit scope");
}

void test_large_churn() {
    separator("Repeated Large Allocation Churn");
    for (int i = 0; i < 20; i++) {
        char *big = (char *)gc_malloc(LARGE_SIZE);
        if (big) {
            big[0] = (char)('0' + (i % 10));
            big[LARGE_SIZE - 1] = 'Z';
        }
        gc_cycle();
    }
    separator("Large churn exit scope");
}

void test_huge_single_alloc() {
    separator("Huge Single Allocation (32 MB)");
    char *huge = (char *)gc_malloc(HUGE_SIZE);
    if (huge) {
        memset(huge, 0x42, HUGE_SIZE);
        printf("Allocated 32 MB at %p (first byte=0x%02x)\n",
               (void *)huge, (unsigned char)huge[0]);
    }
    gc_cycle();

    huge = NULL;
    gc_cycle();
    separator("Huge allocation exit scope");
}

void test_register_clobber_stress() {
    separator("Register / Stack Frame Clobber Stress");
    volatile uintptr_t v1 = 0x1122334455667788ULL;
    volatile uintptr_t v2 = 0x99AABBCCDDEEFF00ULL;
    volatile uintptr_t v3 = 0x0F1E2D3C4B5A6978ULL;
    volatile uintptr_t v4 = 0xA5A5A5A55A5A5A5AULL;

    char *msg = (char *)gc_malloc(64);
    if (msg) snprintf(msg, 64, "Clobber test %llu", (unsigned long long)(v1 ^ v2));

    /* Perform arithmetic across volatile locals before GC */
    uintptr_t acc = 0;
    for (int i = 0; i < 1000; i++) {
        v1 = (v1 * 1664525ULL) + 1013904223ULL;
        v2 ^= (v3 + (uintptr_t)i);
        v3 = (v4 >> 1) ^ v1;
        acc += (v1 ^ v2 ^ v3 ^ v4);
    }
    printf("Accumulator: %llu, msg: %s\n",
           (unsigned long long)acc, msg ? msg : "(null)");
    gc_cycle();
    separator("Clobber stress exit scope");
}

void test_linked_list_splice() {
    separator("Linked List Mid-Chain Splice");
    Node *n1 = (Node *)gc_malloc(sizeof(Node));
    Node *n2 = (Node *)gc_malloc(sizeof(Node));
    Node *n3 = (Node *)gc_malloc(sizeof(Node));
    Node *n4 = (Node *)gc_malloc(sizeof(Node));

    if (n1 && n2 && n3 && n4) {
        n1->value = 1; n1->next = n2;
        n2->value = 2; n2->next = n3;
        n3->value = 3; n3->next = n4;
        n4->value = 4; n4->next = NULL;

        /* Splice out n2 and n3 */
        n1->next = n4;
        n2 = NULL;
        n3 = NULL;
    }
    gc_cycle();
    printf("Spliced list head=%p -> next=%p\n",
           (void *)n1, n1 ? (void *)n1->next : NULL);
    separator("Splice exit scope");
}

void test_mixed_graph_and_cycles() {
    separator("Mixed DAG + Cycle Subgraph");
    Cycle *entry = (Cycle *)gc_malloc(sizeof(Cycle));
    Cycle *c1 = (Cycle *)gc_malloc(sizeof(Cycle));
    Cycle *c2 = (Cycle *)gc_malloc(sizeof(Cycle));
    int *leaf = (int *)gc_malloc(sizeof(int));

    if (entry && c1 && c2 && leaf) {
        entry->id = 100;
        c1->id = 101;
        c2->id = 102;
        *leaf = 9001;

        entry->other = c1;
        c1->other = c2;
        c2->other = c1; /* cycle between c1 and c2 */
    }
    gc_cycle();

    /* Cut entry so the cycle becomes unreachable */
    entry = NULL;
    c1 = NULL;
    c2 = NULL;
    gc_cycle();
    if (leaf) printf("Leaf still reachable: %d\n", *leaf);
    separator("Mixed graph exit scope");
}

void debug_test() {
    gc_cycle();
    gc_print_heap();
    flush_stdin();
    printf("Press Enter to continue...");
    getchar();
}

void trigger_test(void (*function)(void)) {
    function();
    debug_test();
}

typedef void (*TestFunc)(void);

typedef struct {
    const char *name;
    TestFunc func;
} TestEntry;

void test_run_all_suite(void);

TestEntry tests[] = {
    { "manual_gc_cycle", gc_cycle },
    { "test_basic", test_basic },
    { "test_large_alloc", test_large_alloc },
    { "test_many_small", test_many_small },
    { "test_dangling", test_dangling },
    { "test_linked_list", test_linked_list },
    { "test_cycle", test_cycle },
    { "test_interior_pointer", test_interior_pointer },
    { "test_stack_roots", test_stack_roots },
    { "test_overwrite", test_overwrite },
    { "test_fragmentation", test_fragmentation },
    { "test_repeated_gc", test_repeated_gc },
    { "test_deep_stack", test_deep_stack },
    { "test_false_pointers", test_false_pointers },
    { "test_alignment", test_alignment },
    { "test_massive", test_massive },
    { "test_zero_and_tiny_allocs", test_zero_and_tiny_allocs },
    { "test_self_cycle", test_self_cycle },
    { "test_long_cycle_chain", test_long_cycle_chain },
    { "test_binary_tree", test_binary_tree },
    { "test_doubly_linked_list", test_doubly_linked_list },
    { "test_heap_ptr_array", test_heap_ptr_array },
    { "test_static_globals", test_static_globals },
    { "test_unaligned_interior_offsets", test_unaligned_interior_offsets },
    { "test_interleaved_survival", test_interleaved_survival },
    { "test_churn_with_live_anchor", test_churn_with_live_anchor },
    { "test_large_churn", test_large_churn },
    { "test_huge_single_alloc", test_huge_single_alloc },
    { "test_register_clobber_stress", test_register_clobber_stress },
    { "test_linked_list_splice", test_linked_list_splice },
    { "test_mixed_graph_and_cycles", test_mixed_graph_and_cycles },
    { "test_run_all_suite", test_run_all_suite }
};

int num_tests = sizeof(tests) / sizeof(tests[0]);

/* Run every individual test (excluding manual_gc_cycle and test_run_all_suite) */
void test_run_all_suite(void) {
    separator("Running Full Test Suite");
    for (int i = 1; i < num_tests - 1; i++) {
        printf("\n>>> [%d/%d] %s <<<\n", i, num_tests - 2, tests[i].name);
        tests[i].func();
    }
    separator("Full Test Suite Complete");
}

void select_option(int input) {
    if (input < 1 || input > num_tests) {
        printf("Invalid choice (%d). Defaulting to test_basic.\n", input);
        trigger_test(test_basic);
        return;
    }
    trigger_test(tests[input - 1].func);
}

void print_prompt() {
    printf("\n=== Select a test to run ===\n");
    printf(" 0) Exit\n");

    for (int i = 0; i < num_tests; i++) {
        printf("%2d) %s\n", i + 1, tests[i].name);
    }

    printf("Enter your choice: ");
}

// ---------- Main ----------
int main(int argc, char** argv) {
    
    //gc_debug_all();
    gc_debug_collector();
    gc_debug_errors();
    gc_disable_interior_ptr();

    if(argc > 1){
        test_run_all_suite();
        return 0;
    }

    int input = 0;

    do {
        print_prompt();
        if (scanf("%d", &input) != 1) {
            printf("Please enter a valid number.\n");
            flush_stdin();
            input = -1;
            continue;
        }
        if (input > 0) {
            select_option(input);
        }
    } while (input != 0);

    separator("Final Heap State");
    gc_print_heap();

    return 0;
}
