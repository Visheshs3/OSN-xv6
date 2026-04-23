#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"

struct spinlock tickslock;
uint ticks;

extern char trampoline[], uservec[];

// in kernelvec.S, calls kerneltrap().
void kernelvec();

extern int devintr();

void
trapinit(void)
{
  initlock(&tickslock, "time");
}

// set up to take exceptions and traps while in the kernel.
void
trapinithart(void)
{
  w_stvec((uint64)kernelvec);
}

//converts ELF permissions to pte flags
static int flags2perm(int flags)
{
    int perm = 0;
    if(flags & 0x1)
      perm = PTE_X;
    if(flags & 0x2)
      perm |= PTE_W;
    return perm;
}


//
// handle an interrupt, exception, or system call from user space.
// called from, and returns to, trampoline.S
// return value is user satp for trampoline.S to switch to.
//
uint64
usertrap(void)
{
  int which_dev = 0;

  if((r_sstatus() & SSTATUS_SPP) != 0)
    panic("usertrap: not from user mode");

  // send interrupts and exceptions to kerneltrap(),
  // since we're now in the kernel.
  w_stvec((uint64)kernelvec);  //DOC: kernelvec

  struct proc *p = myproc();
  
  // save user program counter.
  p->trapframe->epc = r_sepc();
  
  if(r_scause() == 8){
    // system call

    if(killed(p))
      kexit(-1);

    // sepc points to the ecall instruction,
    // but we want to return to the next instruction.
    p->trapframe->epc += 4;

    // an interrupt will change sepc, scause, and sstatus,
    // so enable only now that we're done with those registers.
    intr_on();

    syscall();
  } else if((which_dev = devintr()) != 0){
    // ok
  } 
else if(r_scause() == 12 || r_scause() == 15 || r_scause() == 13){
    uint64 va2 = r_stval();  // va that caused page fault
    // If its the write fault then make it dirty and give weite permission, if its present in the mem
    char* mem = 0;
    struct elfhdr elf;
    struct proghdr ph;
    uint permissions = 0;
    uint64 stack_bottom = TRAPFRAME - (p->stackpages + 1) * PGSIZE;
    uint64 va = PGROUNDDOWN(va2);

    if ((va2 >= p->sz) && (va2 >= TRAPFRAME || va2 < stack_bottom)){
      printf("[%d] KILL invalid-access va=0x%lx access=%s\n", p->pid, r_stval(), (r_scause() == 15) ? "write" : "read");
      setkilled(p);
      goto out;
    }

    pte_t *pte = walk(p->pagetable, va, 0);

    if(r_scause() == 15 && pte != 0 && (*pte & PTE_V) && !(*pte & PTE_W)) {
        *pte |= PTE_D; 
        *pte |= PTE_W;
        goto out;
    }
    
    const char *access_type = (r_scause() == 15) ? "write" : ((r_scause() == 13) ? "read" : "exec");
    if(pte && (*pte & PTE_S))
      printf("[%d] PAGEFAULT va=0x%lx access=%s cause=\"swap\"\n", p->pid, va2, access_type);
    else if(va2 < TRAPFRAME && va2 >= stack_bottom)
      printf("[%d] PAGEFAULT va=0x%lx access=%s cause=\"stack\"\n", p->pid, va2, access_type);
    else{
      int segment_found = 0;

      ilock(p->exe_file);
      if(readi(p->exe_file, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
        goto bad;
      // Find the program segment that this virtual address belongs to.
      for(int i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
        if(readi(p->exe_file, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
          goto bad;
        if(ph.type != ELF_PROG_LOAD)
          continue;
        if( va >= ph.vaddr && va < ph.vaddr + ph.memsz){
          segment_found = 1;
          break;
        }
      }
      iunlock(p->exe_file);

      if(segment_found)
        printf("[%d] PAGEFAULT va=0x%lx access=%s cause=\"code\"\n", p->pid, va2, access_type);
      else
        printf("[%d] PAGEFAULT va=0x%lx access=%s cause=\"heap\"\n", p->pid, va2, access_type);
    }

    

    if(pte != 0 && (*pte & PTE_S)) {
        if(swap_in(p, va) < 0) {
            setkilled(p);
            goto out;
        }
        goto out;
    }

    // If page already exists, we are just updating permissions (e.g., adding PTE_X).
    if(pte != 0 && (*pte & PTE_V)) {
        mem = (char*)PTE2PA(*pte); 
    } else {
      mem = kalloc();
      if (mem == 0) { // if we cannot allocate memory then we need to find a victim page
        printf("[%d] MEMFULL\n", p->pid);
        
        int victim_idx = find_victim(p);
        if(victim_idx == -1) {
          printf("[%d] usertrap: no victim found for eviction\n", p->pid);
            setkilled(p);
            goto out;
        }
        
        if(swap_out(p, victim_idx) < 0){
            printf("[%d] KILL swap-exhausted\n", p->pid);
            setkilled(p);
            goto out;
        }
        mem = kalloc(); // This should now succeed.
        if(!mem){
          setkilled(p);
            goto out;
        }
      }
      memset(mem, 0, PGSIZE);
    }
    
    int segment_found = 0;

    ilock(p->exe_file);
    if(readi(p->exe_file, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
      goto bad;

    // Find the program segment that this virtual address belongs to.
    for(int i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
      if(readi(p->exe_file, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
        goto bad;
      if(ph.type != ELF_PROG_LOAD)
        continue;
      
      if( va >= ph.vaddr && va < ph.vaddr + ph.memsz){
        segment_found = 1;
        permissions = (flags2perm(ph.flags) | PTE_R | PTE_U) & ~(PTE_W) ;
        // Correctly calculate the offset in the file and the number of bytes to read.
        uint page_offset_in_segment = va - ph.vaddr;
        if (page_offset_in_segment < ph.filesz) {
            uint file_offset = ph.off + page_offset_in_segment;
            uint bytes_to_read = ph.filesz - page_offset_in_segment;
            if (bytes_to_read > PGSIZE) {
                bytes_to_read = PGSIZE;
            }
            // Read from the executable into our physical page.
            if(readi(p->exe_file, 0, (uint64)mem, file_offset, bytes_to_read) < 0)
                goto bad;
        }
        break;
      }
    }
    iunlock(p->exe_file);

    // If the VA is not in any program segment, it's a heap/stack page.
    if(!segment_found) {
      printf("[%d] ALLOC va=0x%lx\n", p->pid, va);
      permissions = PTE_R | PTE_U;
      // The page is already zeroed from kalloc.
    }else {
      printf("[%d] LOADEXEC va=0x%lx\n", p->pid, va);
    }
    
    // If we allocated a new page, map it. Otherwise, update permissions of the existing one.
    if(pte == 0 || !(*pte & PTE_V)) {
      if(mappages(p->pagetable, va, PGSIZE, (uint64)mem, permissions) != 0){
        kfree(mem);
        setkilled(p);
        goto out;
      }
      int res_slot;
      if((res_slot = add_resident_page(p, va)) < 0){
        setkilled(p);
        goto out;
      }
      if(va2 < TRAPFRAME && va2 >= stack_bottom){
        p->stackpages++;
      }
      printf("[%d] RESIDENT va=0x%lx seq=%d\n", p->pid, va, p->resident_pages[res_slot].seq);
    }
    else{
      *pte |= permissions;
      if(va2 < TRAPFRAME && va2 >= stack_bottom){
        p->stackpages++;
      }
      sfence_vma(); // Flush TLB
    }

    goto out;

  bad:
    iunlock(p->exe_file);
    printf("usertrap(): failed to handle page fault pid=%d\n", p->pid);
    if(mem && (pte == 0 || !(*pte & PTE_V))) // Only free if we newly allocated it
        kfree(mem);
    setkilled(p);
  }
 else {
    printf("usertrap(): unexpected scause 0x%lx pid=%d\n", r_scause(), p->pid);
    printf("            sepc=0x%lx stval=0x%lx\n", r_sepc(), r_stval());
    setkilled(p);
  }

out:
  if(killed(p))
    kexit(-1);

  // give up the CPU if this is a timer interrupt.
  if(which_dev == 2)
    yield();

  prepare_return();

  // the user page table to switch to, for trampoline.S
  uint64 satp = MAKE_SATP(p->pagetable);

  // return to trampoline.S; satp value in a0.
  return satp;
}

//
// set up trapframe and control registers for a return to user space
//
void
prepare_return(void)
{
  struct proc *p = myproc();

  // we're about to switch the destination of traps from
  // kerneltrap() to usertrap(). because a trap from kernel
  // code to usertrap would be a disaster, turn off interrupts.
  intr_off();

  // send syscalls, interrupts, and exceptions to uservec in trampoline.S
  uint64 trampoline_uservec = TRAMPOLINE + (uservec - trampoline);
  w_stvec(trampoline_uservec);

  // set up trapframe values that uservec will need when
  // the process next traps into the kernel.
  p->trapframe->kernel_satp = r_satp();         // kernel page table
  p->trapframe->kernel_sp = p->kstack + PGSIZE; // process's kernel stack
  p->trapframe->kernel_trap = (uint64)usertrap;
  p->trapframe->kernel_hartid = r_tp();         // hartid for cpuid()

  // set up the registers that trampoline.S's sret will use
  // to get to user space.
  
  // set S Previous Privilege mode to User.
  unsigned long x = r_sstatus();
  x &= ~SSTATUS_SPP; // clear SPP to 0 for user mode
  x |= SSTATUS_SPIE; // enable interrupts in user mode
  w_sstatus(x);

  // set S Exception Program Counter to the saved user pc.
  w_sepc(p->trapframe->epc);
}

// interrupts and exceptions from kernel code go here via kernelvec,
// on whatever the current kernel stack is.
void 
kerneltrap()
{
  int which_dev = 0;
  uint64 sepc = r_sepc();
  uint64 sstatus = r_sstatus();
  uint64 scause = r_scause();
  
  if((sstatus & SSTATUS_SPP) == 0)
    panic("kerneltrap: not from supervisor mode");
  if(intr_get() != 0)
    panic("kerneltrap: interrupts enabled");

  if((which_dev = devintr()) == 0){
    // interrupt or trap from an unknown source
    printf("scause=0x%lx sepc=0x%lx stval=0x%lx\n", scause, r_sepc(), r_stval());
    panic("kerneltrap");
  }

  // give up the CPU if this is a timer interrupt.
  if(which_dev == 2 && myproc() != 0)
    yield();

  // the yield() may have caused some traps to occur,
  // so restore trap registers for use by kernelvec.S's sepc instruction.
  w_sepc(sepc);
  w_sstatus(sstatus);
}

void
clockintr()
{
  if(cpuid() == 0){
    acquire(&tickslock);
    ticks++;
    wakeup(&ticks);
    release(&tickslock);
  }

  // ask for the next timer interrupt. this also clears
  // the interrupt request. 1000000 is about a tenth
  // of a second.
  w_stimecmp(r_time() + 1000000);
}

// check if it's an external interrupt or software interrupt,
// and handle it.
// returns 2 if timer interrupt,
// 1 if other device,
// 0 if not recognized.
int
devintr()
{
  uint64 scause = r_scause();

  if(scause == 0x8000000000000009L){
    // this is a supervisor external interrupt, via PLIC.

    // irq indicates which device interrupted.
    int irq = plic_claim();

    if(irq == UART0_IRQ){
      uartintr();
    } else if(irq == VIRTIO0_IRQ){
      virtio_disk_intr();
    } else if(irq){
      printf("unexpected interrupt irq=%d\n", irq);
    }

    // the PLIC allows each device to raise at most one
    // interrupt at a time; tell the PLIC the device is
    // now allowed to interrupt again.
    if(irq)
      plic_complete(irq);

    return 1;
  } else if(scause == 0x8000000000000005L){
    // timer interrupt.
    clockintr();
    return 2;
  } else {
    return 0;
  }
}

