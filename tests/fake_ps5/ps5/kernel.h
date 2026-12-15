/* Stand-in for the console SDK's ps5/kernel.h, for the host test of the
 * injector (tests/test_inject.c): the same declarations, with the behaviour
 * of the kernel calls modelled in the test. */
#ifndef FAKE_PS5_KERNEL_H
#define FAKE_PS5_KERNEL_H

#include <stdint.h>
#include <sys/types.h>

int      kernel_get_vmem_protection(pid_t pid, intptr_t addr, size_t len);
int      kernel_set_vmem_protection(pid_t pid, intptr_t addr, size_t len, int prot);
int      kernel_dynlib_handle(pid_t pid, const char *basename, uint32_t *handle);
intptr_t kernel_dynlib_dlsym(pid_t pid, uint32_t handle, const char *sym);
uint64_t kernel_get_ucred_authid(pid_t pid);
int32_t  kernel_set_ucred_authid(pid_t pid, uint64_t authid);
int32_t  kernel_get_ucred_caps(pid_t pid, uint8_t caps[16]);
int32_t  kernel_set_ucred_caps(pid_t pid, const uint8_t caps[16]);

#endif
