#include <linux/compat.h>
#include <linux/errno.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "stack.h"

#define DEFAULT_STACK_SIZE 16

static struct Stack shared_stack;

static void free_state(struct rcu_head *rcu) {
  struct StackState *state = container_of(rcu, struct StackState, rcu);

  kfree(state->removed);
  kfree(state);
}

/* Вызывается только после успешной замены состояния */
static void retire_state(struct Stack *stack, struct StackState *state, struct Node *removed) {
  state->removed = removed;
  call_srcu(&stack->readers, &state->rcu, free_state);
}

static int stack_open(struct inode *inode, struct file *file) {
  struct StackState *state;
  int result = nonseekable_open(inode, file);

  if (result != 0) return result;

  /* Одновременные первые open публикуют только один пустой стек */
  if (rcu_access_pointer(shared_stack.state) == NULL) {
    state = kzalloc(sizeof(*state), GFP_KERNEL);
    if (state == NULL) return -ENOMEM;

    state->maxsize = DEFAULT_STACK_SIZE;
    if (cmpxchg(&shared_stack.state, NULL, state) != NULL) kfree(state);
  }

  file->private_data = &shared_stack;
  return 0;
}

static int stack_release(struct inode *inode, struct file *file) {
  file->private_data = NULL;
  return 0;
}

static ssize_t stack_write(struct file *file, const char __user *buffer, size_t length, loff_t *offset) {
  struct Stack *stack = file->private_data;
  struct StackState *old, *updated = NULL;
  struct Node *node = NULL;
  s32 value;
  ssize_t result;
  int index;

  if (length == 0) return 0;
  if (length != sizeof(value)) return -EINVAL;
  if (copy_from_user(&value, buffer, sizeof(value))) return -EFAULT;

  for (;;) {
    if (signal_pending(current)) {
      result = -ERESTARTSYS;
      break;
    }

    index = srcu_read_lock(&stack->readers);
    old = srcu_dereference(stack->state, &stack->readers);

    if (old->size >= old->maxsize) {
      result = -ERANGE;
      goto unlock;
    }

    /* Кандидаты принадлежат этому вызову до успешной публикации. */
    if (node == NULL) node = kmalloc(sizeof(*node), GFP_KERNEL);
    if (updated == NULL) updated = kmalloc(sizeof(*updated), GFP_KERNEL);
    if (node == NULL || updated == NULL) {
      result = -ENOMEM;
      goto unlock;
    }

    node->value = value;
    node->next = old->head;
    updated->head = node;
    updated->size = old->size + 1;
    updated->maxsize = old->maxsize;

    /* Вершина, количество и лимит публикуются одним CAS указателя */
    if (cmpxchg(&stack->state, old, updated) == old) {
      retire_state(stack, old, NULL);
      srcu_read_unlock(&stack->readers, index);
      return sizeof(value);
    }

    srcu_read_unlock(&stack->readers, index);
    cond_resched();
  }

  goto free_candidates;
unlock:
  srcu_read_unlock(&stack->readers, index);
free_candidates:
  kfree(updated);
  kfree(node);
  return result;
}

static ssize_t stack_read(struct file *file, char __user *buffer, size_t length, loff_t *offset) {
  struct Stack *stack = file->private_data;
  struct StackState *old, *updated = NULL;
  struct Node *node;
  ssize_t result;
  int index;

  if (length == 0) return 0;
  if (length != sizeof(s32)) return -EINVAL;

  for (;;) {
    if (signal_pending(current)) {
      result = -ERESTARTSYS;
      break;
    }

    index = srcu_read_lock(&stack->readers);
    old = srcu_dereference(stack->state, &stack->readers);
    node = old->head;

    if (node == NULL) {
      result = 0;
      goto unlock;
    }

    if (updated == NULL) updated = kmalloc(sizeof(*updated), GFP_KERNEL);
    if (updated == NULL) {
      result = -ENOMEM;
      goto unlock;
    }

    updated->head = node->next;
    updated->size = old->size - 1;
    updated->maxsize = old->maxsize;

    if (copy_to_user(buffer, &node->value, sizeof(node->value))) {
      result = -EFAULT;
      goto unlock;
    }

    if (cmpxchg(&stack->state, old, updated) == old) {
      retire_state(stack, old, node);
      srcu_read_unlock(&stack->readers, index);
      return sizeof(s32);
    }

    srcu_read_unlock(&stack->readers, index);
    cond_resched();
  }

  goto free_candidate;
unlock:
  srcu_read_unlock(&stack->readers, index);
free_candidate:
  kfree(updated);
  return result;
}

static long stack_ioctl(struct file *file, unsigned int command, unsigned long argument) {
  struct Stack *stack = file->private_data;
  struct StackState *old, *updated = NULL;
  s32 maxsize;
  int index, result;

  if (command != INT_STACK_SET_SIZE) return -ENOTTY;
  if (copy_from_user(&maxsize, (void __user *)argument, sizeof(maxsize)))
    return -EFAULT;
  if (maxsize <= 0) return -EINVAL;

  for (;;) {
    if (signal_pending(current)) {
      result = -ERESTARTSYS;
      break;
    }

    index = srcu_read_lock(&stack->readers);
    old = srcu_dereference(stack->state, &stack->readers);

    if ((size_t)maxsize < old->size) {
      result = -EINVAL;
      goto unlock;
    }
    if ((size_t)maxsize == old->maxsize) {
      result = 0;
      goto unlock;
    }

    if (updated == NULL) updated = kmalloc(sizeof(*updated), GFP_KERNEL);
    if (updated == NULL) {
      result = -ENOMEM;
      goto unlock;
    }

    updated->head = old->head;
    updated->size = old->size;
    updated->maxsize = (size_t)maxsize;

    if (cmpxchg(&stack->state, old, updated) == old) {
      retire_state(stack, old, NULL);
      srcu_read_unlock(&stack->readers, index);
      return 0;
    }

    srcu_read_unlock(&stack->readers, index);
    cond_resched();
  }

  goto free_candidate;
unlock:
  srcu_read_unlock(&stack->readers, index);
free_candidate:
  kfree(updated);
  return result;
}

static const struct file_operations stack_operations = {
  .owner = THIS_MODULE,
  .open = stack_open,
  .release = stack_release,
  .read = stack_read,
  .write = stack_write,
  .unlocked_ioctl = stack_ioctl,
#ifdef CONFIG_COMPAT
  .compat_ioctl = compat_ptr_ioctl,
#endif
};

static struct miscdevice stack_device = {
  .minor = MISC_DYNAMIC_MINOR,
  .name = "int_stack",
  .fops = &stack_operations,
  .mode = 0600,
};

static int __init stack_init(void) {
  int result = init_srcu_struct(&shared_stack.readers);

  if (result != 0) return result;

  result = misc_register(&stack_device);
  if (result != 0) {
    cleanup_srcu_struct(&shared_stack.readers);
    return result;
  }

  pr_info("int_stack: registered /dev/int_stack (CAS)\n");
  return 0;
}

static void __exit stack_exit(void) {
  struct StackState *state;
  struct Node *node, *next;

  misc_deregister(&stack_device);

  srcu_barrier(&shared_stack.readers);
  state = rcu_dereference_protected(shared_stack.state, 1);

  if (state != NULL) {
    for (node = state->head; node != NULL; node = next) {
      next = node->next;
      kfree(node);
    }
    kfree(state);
  }

  cleanup_srcu_struct(&shared_stack.readers);
  pr_info("int_stack: unloaded\n");
}

module_init(stack_init);
module_exit(stack_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("a1unade");
MODULE_DESCRIPTION("Integer stack character device with CAS updates");
