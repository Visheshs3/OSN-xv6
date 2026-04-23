#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"
#include "stat.h"
#include "fcntl.h"
#include "fs.h"
#include "file.h"

//static int loadseg(pde_t *, uint64, struct inode *, uint, uint);
static struct file*
create_and_open_file(struct proc *p);
// map ELF permissions to PTE permission bits.
int flags2perm(int flags)
{
    int perm = 0;
    if(flags & 0x1)
      perm = PTE_X;
    if(flags & 0x2)
      perm |= PTE_W;
    return perm;
}

//
// the implementation of the exec() system call
//
int
kexec(char *path, char **argv)
{
  char *s, *last;
  int i, off;
  uint64 argc, sz = 0, sp, ustack[MAXARG], stackbase, stackpages = 0;
  struct elfhdr elf;
  struct inode *ip;
  struct proghdr ph;
  pagetable_t pagetable = 0, oldpagetable;
  struct proc *p = myproc();

  begin_op();

  // Open the executable file.
  if((ip = namei(path)) == 0){
    end_op();
    return -1;
  }
  ilock(ip);

  // Read the ELF header.
  if(readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
    goto bad;

  // Is this really an ELF file?
  if(elf.magic != ELF_MAGIC)
    goto bad;

  if((pagetable = proc_pagetable(p)) == 0)
    goto bad;
  // [pid X] INIT-LAZYMAP text=[0xA,0xB) data=[0xC,0xD) heap_start=0xE stack_top=0xF

  uint64 text_start = 0, data_start = 0, heap_start = 0;
  uint64 text_end = 0, data_end =0, stack_top = 0;


  // Load program into memory.
  for(i=0, off=elf.phoff; i<elf.phnum; i++, off+=sizeof(ph)){
    if(readi(ip, 0, (uint64)&ph, off, sizeof(ph)) != sizeof(ph))
      goto bad;
    if(ph.type != ELF_PROG_LOAD)
      continue;
    if(ph.memsz < ph.filesz)
      goto bad;
    if(ph.vaddr + ph.memsz < ph.vaddr)
      goto bad;
    if(ph.vaddr % PGSIZE != 0)
      goto bad;
    
    // for text part which is read and exec
    if((ph.flags & ELF_PROG_FLAG_EXEC) && (ph.flags & ELF_PROG_FLAG_READ)){
      if(!text_start)
      text_start = ph.vaddr;
      text_end = ph.vaddr + ph.memsz;
    }
    if((ph.flags & ELF_PROG_FLAG_WRITE) && (ph.flags & ELF_PROG_FLAG_READ)){
      if(!data_start)
      data_start = ph.vaddr;
      data_end = ph.vaddr + ph.memsz;
    }
    if(ph.vaddr + ph.memsz > sz) sz = ph.vaddr + ph.memsz;
  }

  heap_start = sz;
  if(p->exe_file) {
    iput(p->exe_file);
  }

  p->exe_file = ip;

  idup(ip);


  if(ip)
  iunlockput(ip);

  end_op();
  ip = 0;

  // p = myproc();  reduntant removed
  uint64 oldsz = p->sz;
  uint64 prev_stackpages = p->stackpages;
  
  p->next_fifo_seq = 0;
  p->resident_page_count = 0;
  p->num_swapped_pages = 0;
  p->swap_file = 0;
  for (int i = 0; i < MAX_RESIDENT_PAGES; i++) {
    p->resident_pages[i].va = 0;
    p->resident_pages[i].seq = -1;
  }
  for (int i = 0; i < MAX_SWAP_PAGES / 32; i++) {
    p->swap_slot_usage[i] = 0;
  }

  // Allocate some pages at the next page boundary.
  // Make the first inaccessible as a stack guard.
  // Use the rest as the user stack.
  sz = PGROUNDUP(sz);
  stack_top = TRAPFRAME;
  uint64 stack_bottom = stack_top - (USERSTACK + 1) * PGSIZE;
  uint64 sz1;
  if((sz1 = uvmalloc(pagetable, stack_bottom, stack_top, PTE_W | PTE_R | PTE_D)) == 0)
    goto bad;
  uvmclear(pagetable, stack_bottom);
  stackpages = 1;
  sp = stack_top;
  stackbase = sp - USERSTACK*PGSIZE;
  if (add_resident_page(p, stack_top - PGSIZE) < 0){
    goto bad;
  }

  // Copy argument strings into new stack, remember their
  // addresses in ustack[].
  for(argc = 0; argv[argc]; argc++) {
    if(argc >= MAXARG)
      goto bad;
    sp -= strlen(argv[argc]) + 1;
    sp -= sp % 16; // riscv sp must be 16-byte aligned
    if(sp < stackbase)
      goto bad;
    if(copyout(pagetable, sp, argv[argc], strlen(argv[argc]) + 1) < 0)
      goto bad;
    ustack[argc] = sp;
  }
  ustack[argc] = 0;

  // push a copy of ustack[], the array of argv[] pointers.
  sp -= (argc+1) * sizeof(uint64);
  sp -= sp % 16;
  if(sp < stackbase)
    goto bad;
  if(copyout(pagetable, sp, (char *)ustack, (argc+1)*sizeof(uint64)) < 0)
    goto bad;

  // a0 and a1 contain arguments to user main(argc, argv)
  // argc is returned via the system call return
  // value, which goes in a0.
  p->trapframe->a1 = sp;

  // Save program name for debugging.
  for(last=s=path; *s; s++)
    if(*s == '/')
      last = s+1;
  safestrcpy(p->name, last, sizeof(p->name));
  if((p->swap_file = create_and_open_file(p)) == 0){
    goto bad;
  }
  
  // Commit to the user image.
  oldpagetable = p->pagetable;
  p->pagetable = pagetable;
  p->sz = sz;
  p->trapframe->epc = elf.entry;  // initial program counter = ulib.c:start()
  p->trapframe->sp = sp; // initial stack pointer
  p->stackpages = stackpages; // initial stack pages
  proc_freepagetable(oldpagetable, oldsz, prev_stackpages);

  printf("[%d] INIT-LAZYMAP text=[0x%lx,0x%lx) data=[0x%lx,0x%lx) heap_start=0x%lx stack_top=0x%lx\n", p->pid, text_start, text_end, data_start, data_end, heap_start, stack_top);

  return argc; // this ends up in a0, the first argument to main(argc, argv)

 bad:
  if(pagetable)
    proc_freepagetable(pagetable, sz, stackpages);
  if(ip){
    iunlockput(ip);
    end_op();
  }
  return -1;
}

static struct file*
create_and_open_file(struct proc *p)
{
  char path[16];
  char *prefix = "swap";
  int pid = p->pid;
  int i, prefix_len;
  struct inode *ip;
  struct file *f;
  
  // Copy the prefix "swap" to the path buffer.
  prefix_len = 0;
  while(prefix[prefix_len]){
    path[prefix_len] = prefix[prefix_len];
    prefix_len++;
  }
  i = prefix_len;

  // Manually convert the process ID to a string and append it.
  // We build the number string in reverse order first.
  int num_start = i;
  if(pid == 0){
    path[i++] = '0';
  } else {
    int temp_pid = pid;
    while(temp_pid > 0){
      path[i++] = (temp_pid % 10) + '0';
      temp_pid /= 10;
    }
  }
  path[i] = '\0';

  // Reverse the number part of the string.
  int num_end = i - 1;
  while(num_start < num_end) {
    char temp = path[num_start];
    path[num_start] = path[num_end];
    path[num_end] = temp;
    num_start++;
    num_end--;
  }

  begin_op();
  // Create the file. create() returns a locked inode.
  if ((ip = create(path, T_FILE, 0, 0)) == 0) {
    end_op();
    return 0;
  }
  
  // Allocate a file descriptor.
  if ((f = filealloc()) == 0) {
    iunlockput(ip);
    end_op();
    return 0;
  }
  // Initialize the file descriptor.
  f->type = FD_INODE;
  f->ip = ip;
  f->off = 0;
  f->readable = 1;
  f->writable = 1;

  // The inode is now managed by the file descriptor, so we don't need to unlock it separately.
  // fileclose will handle iunlockput.
  iunlock(ip);
  end_op();
  safestrcpy(p->swap_file_name, path, sizeof(p->swap_file_name));
  return f;
}
