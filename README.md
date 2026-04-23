# xv6-riscv: Demand Paging and Swapping

This repository is a customized version of the [MIT xv6-riscv](https://github.com/mit-pdos/xv6-riscv) educational operating system. It implements advanced memory management features, specifically Demand Paging, Page Swapping, and Page Replacement policies.

## Features Implemented

1. **Lazy Allocation & Demand Paging**:
   - The OS no longer allocates physical memory for the entire process footprint during `exec`. Instead, it allocates pages lazily upon a page fault.
   - Memory segments (text, data, heap, and stack) are loaded on-demand.

2. **Swapping to Disk**:
   - Implemented a swap file mechanism. When physical memory is exhausted, the OS selects a victim page, writes it to a dedicated run-time swap file on disk, and frees the physical frame for the new allocation.
   - When a process accesses a swapped-out page, a page fault occurs, triggering a `swap_in` operation to bring the data back to physical memory.

3. **Page Replacement Policies**:
   - **FIFO (First-In-First-Out)**: The default policy. Evicts the oldest resident page.
   - **Random**: Can be enabled at compile time. Uses a Linear Congruential Generator (LCG) to randomly select a victim page for eviction.

4. **`memstat` System Call**:
   - A custom system call that reports memory statistics for a process, including total pages, resident pages, swapped pages, and individual page states (Unmapped, Resident, Swapped) along with their dirty bits and swap slots.

## Building and Running

You will need a RISC-V "newlib" tool chain and `qemu-system-riscv64`.

To compile and run with the default **FIFO** page replacement policy:
```bash
make clean
make qemu
```

To compile and run with the **Random** page replacement policy:
```bash
make clean
make qemu POLICY=RANDOM
```

## Testing
The project includes user-space test files (e.g., `swaptest`, `memstat`, `grind`) to verify the correctness of the swap mechanism, page faults, and eviction policies.

Run standard tests inside qemu:
```bash
$ usertests
```
