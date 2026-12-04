#ifndef STACK_H
#define STACK_H

#include <linux/ioctl.h>
#include <linux/types.h>

#define INT_STACK_DEVICE "/dev/int_stack"
#define INT_STACK_SET_SIZE _IOW('S', 1, __s32)

#ifdef __KERNEL__
#include <linux/rcupdate.h>
#include <linux/srcu.h>

struct Node {
  s32 value;
  struct Node *next;
};

/* После публикации head, size и maxsize не изменяются */
struct StackState {
  struct Node *head;
  size_t size;
  size_t maxsize;

  /* Только победитель CAS заполняет данные для отложенного освобождения */
  struct Node *removed;
  struct rcu_head rcu;
};

struct Stack {
  struct StackState __rcu *state;
  struct srcu_struct readers;
};
#endif

#endif
