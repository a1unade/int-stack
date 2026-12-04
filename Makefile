ifneq ($(KERNELRELEASE),)
obj-m := int_stack.o
int_stack-y := src/stack/stack.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
CC ?= cc
CPPFLAGS += -Isrc -D_POSIX_C_SOURCE=200809L
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror

.PHONY: all module docker-build docker-run cli clean
all: cli module

cli: kernel_stack
kernel_stack: src/kernel_stack.c src/stack/stack.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $< -o $@

module:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

docker-build:
	docker build -t int-stack .

docker-run:
	docker run --rm -it --name int-stack-lab int-stack

clean:
	$(RM) kernel_stack
	@if [ -d "$(KDIR)" ]; then $(MAKE) -C $(KDIR) M=$(CURDIR) clean; fi
endif
