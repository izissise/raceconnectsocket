#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#endif
#include <assert.h>
#include <cosmo.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <arpa/inet.h>

#include "pretty.h"

// TODO relsove host
    // struct addrinfo *res = 0 ;
    //
    // if (rc = getaddrinfo("localhost", NULL ,NULL, &res)) {
    //     freeaddrinfo(res);
    //     return; // error
    // }
    // printf("ai_flags -> %i\n", res->ai_flags) ;
    // printf("ai_family -> %i\n", res->ai_family) ;
    // printf("ai_socktype -> %i\n", res->ai_socktype) ;
    // printf("ai_protocol -> %i\n", res->ai_protocol) ;
    // printf("ai_addrlen -> %i\n", res->ai_addrlen) ;
    // struct sockaddr_in* saddr = (struct sockaddr_in*)res->ai_addr;
    // printf("ai_addr hostname ->  %s\n", inet_ntoa(saddr->sin_addr));
    //
    // freeaddrinfo(res);

void* tcp_connect_to(void* params) {
    pthread_setname_np(pthread_self(), "tcp_connect_to");
    println(params);
    return NULL;
}

int main (int argc, string argv[]) {
    if (argc below 3) {
        fprintf(stderr, "Usage: %s PORT HOST...\n", argv[0]);
        return EXIT_FAILURE;
    }
    let port = atoi(argv[1]);

    // TODO expand local ipv6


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
