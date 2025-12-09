#include "userprog/syscall.h"
#include <stdio.h>
#include <syscall-nr.h>
#include "threads/interrupt.h"
#include "threads/thread.h"
#include "threads/vaddr.h"
#include "userprog/pagedir.h"
#include "devices/shutdown.h"
#include "filesys/filesys.h"
#include "userprog/process.h"
#include "filesys/file.h"
#include "threads/malloc.h"
#include "devices/input.h"

static struct lock filesys_lock;

static void syscall_handler (struct intr_frame *);

void
syscall_init (void) 
{
  intr_register_int (0x30, 3, INTR_ON, syscall_handler, "syscall");
  lock_init(&filesys_lock);
}


static void
kill_current_process (void)
{
  struct thread *cur = thread_current ();
  if (cur->cp != NULL)
    cur->cp->exit_status = -1;

  printf ("%s: exit(%d)\n", thread_name (), -1);

  thread_exit ();  
}


static void
check_valid_ptr (const void *vaddr)
{
  if (vaddr == NULL || !is_user_vaddr(vaddr) || pagedir_get_page(thread_current()->pagedir, vaddr) == NULL)
  {
    kill_current_process();

  }
}

static void
check_valid_buffer (const void *vaddr, unsigned size)
{
  const char *ptr = (const char *)vaddr;
  for (unsigned i = 0; i < size; i++) 
  {
      check_valid_ptr(ptr + i);
  }
}

static struct file_desc*
find_file_desc(int fd)
{
  struct thread *cur = thread_current();
  struct list_elem *e;
  for (e = list_begin(&cur->file_descriptors); e != list_end(&cur->file_descriptors); e = list_next(e)) {
      struct file_desc *desc = list_entry(e, struct file_desc, elem);
      if (desc->fd == fd) {
          return desc;
      }
  }
  return NULL;
}

static void
syscall_handler (struct intr_frame *f UNUSED) 
{
  void *esp = f->esp;
  check_valid_ptr(esp);
  int syscall_num = *(int *)esp;

  switch (syscall_num)
  {
    case SYS_HALT:
      shutdown_power_off();
      break;

    case SYS_EXIT:
      check_valid_ptr(esp + 4);
      int status = *(int *)(esp + 4);
      struct thread *cur = thread_current();
      if (cur->cp != NULL) {
          cur->cp->exit_status = status;
      }
      printf("%s: exit(%d)\n", thread_name(), status);
      thread_exit();
      break;

    case SYS_EXEC:
      check_valid_ptr(esp + 4);
      char *cmd_line = *(char **)(esp + 4);
      check_valid_ptr(cmd_line); 
      f->eax = process_execute(cmd_line);
      break;

    case SYS_WAIT:
      check_valid_ptr(esp + 4);
      int pid = *(int *)(esp + 4);
      f->eax = process_wait(pid);
      break;

    case SYS_CREATE:
      check_valid_ptr(esp + 4);
      check_valid_ptr(esp + 8);
      char *name = *(char **)(esp + 4);
      unsigned initial_size = *(unsigned *)(esp + 8);
      
      check_valid_ptr(name); 

      lock_acquire(&filesys_lock);
      f->eax = filesys_create(name, initial_size);
      lock_release(&filesys_lock);
      break;

    case SYS_REMOVE:
      check_valid_ptr(esp + 4);
      char *rm_name = *(char **)(esp + 4);
      
      check_valid_ptr(rm_name); 

      lock_acquire(&filesys_lock);
      f->eax = filesys_remove(rm_name);
      lock_release(&filesys_lock);
      break;

    case SYS_OPEN:
      check_valid_ptr(esp + 4);
      char *open_name = *(char **)(esp + 4);
      
      check_valid_ptr(open_name); 

      lock_acquire(&filesys_lock);
      struct file *file = filesys_open(open_name);
      if (file == NULL) {
          f->eax = -1;
      } else {
          struct file_desc *fd_struct = malloc(sizeof(struct file_desc));
          if (fd_struct == NULL) {
              file_close(file); 
              f->eax = -1;
          } else {
              fd_struct->file = file;
              fd_struct->fd = thread_current()->next_fd++;
              list_push_back(&thread_current()->file_descriptors, &fd_struct->elem);
              f->eax = fd_struct->fd;
          }
      }
      lock_release(&filesys_lock);
      break;

    case SYS_FILESIZE:
      check_valid_ptr(esp + 4);
      int fs_fd = *(int *)(esp + 4);
      lock_acquire(&filesys_lock);
      struct file_desc *desc = find_file_desc(fs_fd);
      if (desc != NULL) {
          f->eax = file_length(desc->file);
      } else {
          f->eax = -1;
      }
      lock_release(&filesys_lock);
      break;

    case SYS_READ:
      check_valid_ptr(esp + 4);
      check_valid_ptr(esp + 8);
      check_valid_ptr(esp + 12);
      int r_fd = *(int *)(esp + 4);
      void *r_buffer = *(void **)(esp + 8);
      unsigned r_size = *(unsigned *)(esp + 12);
      
      check_valid_buffer(r_buffer, r_size);

      if (r_fd == 0) { 
          uint8_t *buf = (uint8_t *)r_buffer;
          for (unsigned i = 0; i < r_size; i++) {
              buf[i] = input_getc();
          }
          f->eax = r_size;
      } else {
          lock_acquire(&filesys_lock);
          struct file_desc *r_desc = find_file_desc(r_fd);
          if (r_desc != NULL) {
              f->eax = file_read(r_desc->file, r_buffer, r_size);
          } else {
              f->eax = -1;
          }
          lock_release(&filesys_lock);
      }
      break;

    case SYS_WRITE:
      check_valid_ptr(esp + 4);
      check_valid_ptr(esp + 8);
      check_valid_ptr(esp + 12);
      int w_fd = *(int *)(esp + 4);
      void *w_buffer = *(void **)(esp + 8);
      unsigned w_size = *(unsigned *)(esp + 12);
      
      check_valid_buffer(w_buffer, w_size);

      if (w_fd == 1) { 
          putbuf(w_buffer, w_size);
          f->eax = w_size;
      } else {
          lock_acquire(&filesys_lock);
          struct file_desc *w_desc = find_file_desc(w_fd);
          if (w_desc != NULL) {
              f->eax = file_write(w_desc->file, w_buffer, w_size);
          } else {
              f->eax = 0; 
          }
          lock_release(&filesys_lock);
      }
      break;

    case SYS_SEEK:
      check_valid_ptr(esp + 4);
      check_valid_ptr(esp + 8);
      int s_fd = *(int *)(esp + 4);
      unsigned position = *(unsigned *)(esp + 8);
      
      lock_acquire(&filesys_lock);
      struct file_desc *s_desc = find_file_desc(s_fd);
      if (s_desc != NULL) {
          file_seek(s_desc->file, position);
      }
      lock_release(&filesys_lock);
      break;

    case SYS_TELL:
      check_valid_ptr(esp + 4);
      int t_fd = *(int *)(esp + 4);
      
      lock_acquire(&filesys_lock);
      struct file_desc *t_desc = find_file_desc(t_fd);
      if (t_desc != NULL) {
          f->eax = file_tell(t_desc->file);
      } else {
          f->eax = -1;
      }
      lock_release(&filesys_lock);
      break;

    case SYS_CLOSE:
      check_valid_ptr(esp + 4);
      int c_fd = *(int *)(esp + 4);
      
      lock_acquire(&filesys_lock);
      struct file_desc *c_desc = find_file_desc(c_fd);
      if (c_desc != NULL) {
          file_close(c_desc->file);
          list_remove(&c_desc->elem);
          free(c_desc);
      }
      lock_release(&filesys_lock);
      break;

    default:
      thread_exit();
  }
}