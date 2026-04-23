#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/param.h" // For PGSIZE

// Total heap pages to allocate. Should be > MAX_RESIDENT_PAGES
// to force swapping.
#define HEAP_PAGES 20230

// Recursion depth for stack test.
#define STACK_DEPTH 200

// Size of array on stack in each recursive call.
// A large size ensures we use new stack pages quickly.
#define RECURSION_ARRAY_SIZE (1024)

// Recursive function to consume stack space
void
consume_stack(int depth)
{
  // Allocate a large buffer on the stack for this call
  char buf[RECURSION_ARRAY_SIZE];

  if (depth <= 0) {
    return;
  }
  for(int i = 0; i< RECURSION_ARRAY_SIZE; i++){
    buf[i] = depth;
  }
  // Touch the memory to ensure the page fault happens
  
  // Recurse
  consume_stack(depth - 1);
  
  // A check to prevent the compiler from optimizing away the buffer
  for(int i = 0; i< RECURSION_ARRAY_SIZE; i++){
    if(buf[i] != depth){
      printf("not good\n");
      break;
    }
  }
}

int
main(int argc, char *argv[])
{
  printf("--- Starting Swap Test ---\n");
  printf("This test will allocate %d heap pages and recurse %d times.\n", HEAP_PAGES, STACK_DEPTH);
  printf("Watch the kernel log for EVICT, SWAPOUT, and SWAPIN messages.\n\n");

  // --- Phase 1: Allocate and touch a large amount of heap ---
  printf("--- Phase 1: Allocating and touching heap pages... ---\n");
  
  char *heap = sbrk(HEAP_PAGES * 4096);
  if (heap == (char*)-1) {
    printf("sbrk failed to allocate heap\n");
    exit(1);
  }
  printf("allocated heap pages\n");

  for (int i = 0; i < HEAP_PAGES; i++) {
    // Write to each page to trigger a page fault and force allocation
    char *page = heap + (i * 4096);
    page[0] = i; // Store the page number
  }
  printf("--- Phase 1: Heap allocation complete. All pages touched. ---\n\n");
  
  // Pause to allow user to run memstat if desired
  printf("Pausing for a moment... (run `memstat` in another shell)\n");
  pause(200); // Pause for ~2 seconds
  printf("\n");


  // --- Phase 2: Consume a lot of stack space ---
  printf("--- Phase 2: Consuming stack pages via recursion... ---\n");
  consume_stack(STACK_DEPTH);
  printf("--- Phase 2: Stack consumption complete. ---\n\n");
  
  printf("Pausing again... (run `memstat`)\n");
  pause(200);
  printf("\n");

  // --- Phase 3: Re-access heap to test swap-in ---
  printf("--- Phase 3: Re-validating heap pages (testing swap-in)... ---\n");
  int errors = 0;
  for (int i = 0; i < HEAP_PAGES; i++) {
    char *page = heap + (i * 4096);
    if (page[0] != (char)i) {
      printf("Validation error on heap page %d! Expected %d, got %d\n", i, (char)i, page[0]);
      errors++;
    }
  }

  if (errors == 0) {
    printf("--- Phase 3: Heap re-validation successful. All data was correct. ---\n");
  } else {
    printf("--- Phase 3: Found %d errors during heap re-validation. ---\n", errors);
  }

  printf("\n--- Swap Test Finished ---\n");
  exit(0);
}
