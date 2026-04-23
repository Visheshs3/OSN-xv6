// In user/memstat.c

#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"
#include "kernel/memstat.h"

// Helper function to print page state
const char*
get_state_str(int state)
{
  switch (state) {
    case UNMAPPED: return "UNMAPPED";
    case RESIDENT: return "RESIDENT";
    case SWAPPED:  return "SWAPPED ";
    default:       return "UNKNOWN ";
  }
}

int
main(int argc, char *argv[])
{
  struct proc_mem_stat st;

  if (memstat(&st) < 0) {
    printf("memstat: failed\n");
    exit(1);
  }

  printf("--- Process Memory Stats (PID: %d) ---\n", st.pid);
  printf("Total Pages (Heap/Stack/Guard/etc): %d\n", st.num_pages_total);
  printf("Resident Pages: %d\n", st.num_resident_pages);
  printf("Swapped Pages:  %d\n", st.num_swapped_pages);
  printf("Next FIFO Seq:  %d\n", st.next_fifo_seq);
  printf("\n--- Page Details (showing first %d pages) ---\n", MAX_PAGES_INFO);
  printf("VA         | STATE    | DIRTY | SEQ | SWAP_SLOT\n");
  printf("--------------------------------------------------\n");

  // Loop up to the total number of pages or the max we can report, whichever is smaller
  int limit = (st.num_pages_total < MAX_PAGES_INFO) ? st.num_pages_total : MAX_PAGES_INFO;

  for (int i = 0; i < limit; i++) {
    struct page_stat *p = &st.pages[i];
    
    // Print VA
    printf("0x%lx", p->va);
    
    // Adjust spacing for VA
    if (p->va < 0x1000)      printf("      ");
    else if (p->va < 0x10000) printf("     ");
    else if (p->va < 0x100000)printf("    ");
    else                     printf("   ");

    // Print State
    printf("| %s ", get_state_str(p->state));
    
    // Print Dirty
    printf("| %s   ", p->is_dirty ? "Y" : "N");
    
    // Print Seq
    if(p->seq != -1) {
      if (p->seq < 10) printf("| %d   ", p->seq);
      else if (p->seq < 100) printf("| %d  ", p->seq);
      else printf("| %d ", p->seq);
    } else {
      printf("| N/A ");
    }
    
    // Print Swap Slot
    if(p->swap_slot != -1) {
      if (p->swap_slot < 10) printf("| %d\n", p->swap_slot);
      else if (p->swap_slot < 100) printf("| %d\n", p->swap_slot);
      else printf("| %d\n", p->swap_slot);
    } else {
      printf("| N/A\n");
    }
  }

  exit(0);
}