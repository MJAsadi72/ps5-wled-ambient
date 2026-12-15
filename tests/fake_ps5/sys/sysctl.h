/* Stand-in for FreeBSD's sys/sysctl.h, for the host test of the injector
 * (tests/test_inject.c). The one call the injector makes goes to the test's
 * model. */
#ifndef FAKE_PS5_SYS_SYSCTL_H
#define FAKE_PS5_SYS_SYSCTL_H

#include <sys/types.h>

int fake_sysctl(const int *name, u_int namelen, void *oldp, size_t *oldlenp,
                const void *newp, size_t newlen);
#define sysctl fake_sysctl

#endif
