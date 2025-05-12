#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#endif
#include <assert.h>
#include <cosmo.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <ifaddrs.h>
#include <arpa/inet.h>

#include "pretty.h"

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define MAX_IFACES 16
#define MAX_NAMES  512

void* tcp_connect_to(void* params) {
    pthread_setname_np(pthread_self(), "tcp_connect_to");
    println(params);
    return NULL;
}

string *addr6_ifaces() {
    struct ifaddrs *ifaddr;
    if (getifaddrs(&ifaddr) == -1) {
        perror("getifaddrs");
        exit(EXIT_FAILURE);
    }
    struct ifaddrs *ifaces = ifaddr;
    const int value_off = (MAX_IFACES + 1) * sizeof(string);
    string ifaces_stor = malloc(MAX_IFACES * (IFNAMSIZ + 1) + value_off);
    bzero(ifaces_stor, MAX_IFACES * (IFNAMSIZ + 1) + value_off);
    string *arr = (string*)ifaces_stor;
    string next = &ifaces_stor[value_off];
    let i = 0;
    while (ifaces && i < MAX_IFACES) {
        if (ifaces->ifa_addr->sa_family == AF_INET6) {
            // check not already present
            let j = 0;
            bool duplicate = false;
            while (arr[j]) {
                if (!strncmp(arr[j], ifaces->ifa_name, IFNAMSIZ)) {
                    duplicate = true;
                    break;
                }
                ++j;
            }
            if (not duplicate) {
                strncpy(next, ifaces->ifa_name, IFNAMSIZ);
                arr[i] = next;
                next = next + (IFNAMSIZ + 1);
                ++i;
            }
        }
        ifaces = ifaces->ifa_next;
    }
    freeifaddrs(ifaddr);
    return arr;
}

string *addr6_on_all_ifaces(string addr, string *ifaces, string *ptr, string *max) {
    let len = strlen(addr);
    while (*ifaces && (ptr < max)) {
        let if_len = strlen(*ifaces);
        string e = malloc((len + 4 + if_len) * sizeof(char)); // FIXME malloc in loop
        strncpy(&e[1], addr, 44 + IFNAMSIZ);
        strncpy(&e[len + 2], *ifaces, IFNAMSIZ);
        e[0] = '[';
        e[len + 1] = '%';
        e[len + 2 + if_len] = ']';
        e[len + 3 + if_len] = '\0';
        *ptr = e;
        ++ifaces;
        ++ptr;
    }
    return ptr;
}

int main (uint argc, string argv[]) {
    if (argc below 3) {
        fprintf(stderr, "Usage: %s PORT HOST...\n", argv[0]);
        return EXIT_FAILURE;
    }
    let port = atoi(argv[1]);
    string names[MAX_NAMES + 1] = {NULL};

    string *ifaces6 = NULL;
    string *ptr = &names[0];
    foreach (a, string, argc - 2, &argv[2]) {
        if (ptr >= &names[MAX_NAMES]) break;
        if (startswith(*a, "fe80::")) {
            if (ifaces6 == NULL) {
                ifaces6 = addr6_ifaces();
            }
            ptr = addr6_on_all_ifaces(*a, ifaces6, ptr, &names[MAX_NAMES]);
        } else {
            // just copy
            *ptr = strdup(*a);
            ++ptr;
        }
    }
    *ptr = NULL;

    if (ifaces6 != NULL) {
        free(ifaces6);
    }

    ptr = &names[0];
    while (*ptr) {
        fprintf(stdout, "H %s\n", *ptr);
        ++ptr;
    }

    exit(0);

    let threads = argc - 2;

    // allocate mem space for threads structs
    pthread_t *th = calloc(threads, sizeof(pthread_t));

    // __pledge_mode = PLEDGE_PENALTY_RETURN_EPERM;  // c. greenbean --strace
    // unveil("/dev/null", "rw");
    // unveil(0, 0);
    // pledge("stdio inet", 0);

  // initialize our synchronization data structures, which were written
  // by mike burrows in a library called *nsync we've tailored for libc
  // unassert(!pthread_cond_init(&statuscond, 0));
  // unassert(!pthread_mutex_init(&statuslock, 0));

    sigset_t block;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    sigaddset(&block, SIGHUP);
    sigaddset(&block, SIGQUIT);
    pthread_attr_t attr;
    unassert(!pthread_attr_init(&attr));
    unassert(!pthread_attr_setstacksize(&attr, 65536 - getpagesize()));
    unassert(!pthread_attr_setguardsize(&attr, getpagesize()));
    unassert(!pthread_attr_setsigmask_np(&attr, &block));
    unassert(!pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, 0));

    // exec threads
    fortimes (i, threads) {
        int rc = 0;
        if ((rc = pthread_create(th + i, &attr, tcp_connect_to, (void *)(intptr_t)i))) {
            kprintf("pthread_create failed: %s\n", strerror(rc));
            break;
        }
    }

    // destroy threads
    unassert(!pthread_attr_destroy(&attr));

    return EXIT_SUCCESS;
}
