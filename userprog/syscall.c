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
    cur->cp->exit_sts = -1;

  printf ("%s: exit(%d)\n", thread_name (), -1);

  thread_exit ();  
}


static void
check_ptr (const void *vaddr)
{
  if (vaddr == NULL || !is_user_vaddr(vaddr) || pagedir_get_page(thread_current()->pagedir, vaddr) == NULL)
  {
    kill_current_process();

  }
}

static void
check_buffer (const void *vaddr, unsigned size)
{
  const char *ptr = (const char *)vaddr;
  for (unsigned i = 0; i < size; i++) 
  {
    check_ptr(ptr + i);
  }
}

static struct file_desc*
find_file_desc(int fd)
{
  struct thread *cur = thread_current();
  struct list_elem *e;
  for (e = list_begin(&cur->file_depts); e != list_end(&cur->file_depts); e = list_next(e)) {
      struct file_desc *desc = list_entry(e, struct file_desc, elem);
      if (desc->fd == fd) {
          return desc;
      }
  }
  return NULL;
}

/*SYS_HALT */
static void
handle_halt (void)
{
  shutdown_power_off ();
}

/*SYS_EXIT */
static void
handle_exit (void *esp)
{
  check_ptr (esp + 4);
  int exit_code = *(int *) (esp + 4);
  
  struct thread *current_thread = thread_current ();
  if (current_thread->cp != NULL) 
    {
      current_thread->cp->exit_sts = exit_code;
    }
    
  printf ("%s: exit(%d)\n", thread_name (), exit_code);
  thread_exit ();
}

/*SYS_EXEC */
static void
handle_exec (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  char *executable_cmd = *(char **) (esp + 4);
  
  check_ptr (executable_cmd);
  f->eax = process_execute (executable_cmd);
}

/*SYS_WAIT */
static void
handle_wait (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  int pid_to_wait = *(int *) (esp + 4);
  
  f->eax = process_wait (pid_to_wait);
}

/*SYS_CREATE */
static void
handle_create (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  check_ptr (esp + 8);
  
  char *filename_to_create = *(char **) (esp + 4);
  unsigned file_initial_size = *(unsigned *) (esp + 8);
  
  check_ptr (filename_to_create);

  lock_acquire (&filesys_lock);
  f->eax = filesys_create (filename_to_create, file_initial_size);
  lock_release (&filesys_lock);
}

/*SYS_REMOVE */
static void
handle_remove (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  char *filename_to_remove = *(char **) (esp + 4);
  
  check_ptr (filename_to_remove);

  lock_acquire (&filesys_lock);
  f->eax = filesys_remove (filename_to_remove);
  lock_release (&filesys_lock);
}

/* SYS_OPEN */
static void
handle_open (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  char *filename_to_open = *(char **) (esp + 4);
  
  check_ptr (filename_to_open);

  lock_acquire (&filesys_lock);
  struct file *opened_file = filesys_open (filename_to_open);
  
  if (opened_file == NULL) 
    {
      f->eax = -1;
    } 
  else 
    {
      struct file_desc *new_fd_struct = malloc (sizeof (struct file_desc));
      if (new_fd_struct == NULL) 
        {
          file_close (opened_file);
          f->eax = -1;
        } 
      else 
        {
          new_fd_struct->file = opened_file;
          new_fd_struct->fd = thread_current ()->fd_nxt++;
          list_push_back (&thread_current ()->file_depts, &new_fd_struct->elem);
          f->eax = new_fd_struct->fd;
        }
    }
  lock_release (&filesys_lock);
}

/*  SYS_FILESIZE */
static void
handle_filesize (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  int fd_for_size = *(int *) (esp + 4);
  
  lock_acquire (&filesys_lock);
  struct file_desc *desc_size = find_file_desc (fd_for_size);
  
  if (desc_size != NULL) 
    {
      f->eax = file_length (desc_size->file);
    } 
  else 
    {
      f->eax = -1;
    }
  lock_release (&filesys_lock);
}

/*SYS_READ */
static void
handle_read (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  check_ptr (esp + 8);
  check_ptr (esp + 12);
  
  int fd_read = *(int *) (esp + 4);
  void *buffer_read = *(void **) (esp + 8);
  unsigned size_read = *(unsigned *) (esp + 12);
  
  check_buffer (buffer_read, size_read);

  if (fd_read == 0) 
    { 
      uint8_t *temp_buf = (uint8_t *) buffer_read;
      for (unsigned i = 0; i < size_read; i++) 
        {
          temp_buf[i] = input_getc ();
        }
      f->eax = size_read;
    } 
  else 
    {
      lock_acquire (&filesys_lock);
      struct file_desc *desc_read = find_file_desc (fd_read);
      
      if (desc_read != NULL) 
        {
          f->eax = file_read (desc_read->file, buffer_read, size_read);
        } 
      else 
        {
          f->eax = -1;
        }
      lock_release (&filesys_lock);
    }
}

/* SYS_WRITE */
static void
handle_write (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  check_ptr (esp + 8);
  check_ptr (esp + 12);
  
  int fd_write = *(int *) (esp + 4);
  void *buffer_write = *(void **) (esp + 8);
  unsigned size_write = *(unsigned *) (esp + 12);
  
  check_buffer (buffer_write, size_write);

  if (fd_write == 1) 
    { 
      putbuf (buffer_write, size_write);
      f->eax = size_write;
    } 
  else 
    {
      lock_acquire (&filesys_lock);
      struct file_desc *desc_write = find_file_desc (fd_write);
      
      if (desc_write != NULL) 
        {
          f->eax = file_write (desc_write->file, buffer_write, size_write);
        } 
      else 
        {
          f->eax = 0; 
        }
      lock_release (&filesys_lock);
    }
}

/* SYS_SEEK */
static void
handle_seek (void *esp)
{
  check_ptr (esp + 4);
  check_ptr (esp + 8);
  
  int fd_seek = *(int *) (esp + 4);
  unsigned pos_seek = *(unsigned *) (esp + 8);
  
  lock_acquire (&filesys_lock);
  struct file_desc *desc_seek = find_file_desc (fd_seek);
  
  if (desc_seek != NULL) 
    {
      file_seek (desc_seek->file, pos_seek);
    }
  lock_release (&filesys_lock);
}

/*SYS_TELL */
static void
handle_tell (struct intr_frame *f, void *esp)
{
  check_ptr (esp + 4);
  int fd_tell = *(int *) (esp + 4);
  
  lock_acquire (&filesys_lock);
  struct file_desc *desc_tell = find_file_desc (fd_tell);
  
  if (desc_tell != NULL) 
    {
      f->eax = file_tell (desc_tell->file);
    } 
  else 
    {
      f->eax = -1;
    }
  lock_release (&filesys_lock);
}

/*SYS_CLOSE */
static void
handle_close (void *esp)
{
  check_ptr (esp + 4);
  int fd_close = *(int *) (esp + 4);
  
  lock_acquire (&filesys_lock);
  struct file_desc *desc_close = find_file_desc (fd_close);
  
  if (desc_close != NULL) 
    {
      file_close (desc_close->file);
      list_remove (&desc_close->elem);
      free (desc_close);
    }
  lock_release (&filesys_lock);
}

static void
syscall_handler (struct intr_frame *f UNUSED) 
{
  void *stack_ptr = f->esp;
  check_ptr (stack_ptr);
  
  int system_call_number = *(int *) stack_ptr;

  if (system_call_number == SYS_HALT)
    {
      handle_halt ();
    }
  else if (system_call_number == SYS_EXIT)
    {
      handle_exit (stack_ptr);
    }
  else if (system_call_number == SYS_EXEC)
    {
      handle_exec (f, stack_ptr);
    }
  else if (system_call_number == SYS_WAIT)
    {
      handle_wait (f, stack_ptr);
    }
  else if (system_call_number == SYS_CREATE)
    {
      handle_create (f, stack_ptr);
    }
  else if (system_call_number == SYS_REMOVE)
    {
      handle_remove (f, stack_ptr);
    }
  else if (system_call_number == SYS_OPEN)
    {
      handle_open (f, stack_ptr);
    }
  else if (system_call_number == SYS_FILESIZE)
    {
      handle_filesize (f, stack_ptr);
    }
  else if (system_call_number == SYS_READ)
    {
      handle_read (f, stack_ptr);
    }
  else if (system_call_number == SYS_WRITE)
    {
      handle_write (f, stack_ptr);
    }
  else if (system_call_number == SYS_SEEK)
    {
      handle_seek (stack_ptr);
    }
  else if (system_call_number == SYS_TELL)
    {
      handle_tell (f, stack_ptr);
    }
  else if (system_call_number == SYS_CLOSE)
    {
      handle_close (stack_ptr);
    }
  else
    {
      thread_exit ();
    }
}