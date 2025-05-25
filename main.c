#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#include <libc/calls/calls.h>
#include <libc/sysv/consts/af.h>
#include <stdint.h>
#include <stdio.h>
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

static pthread_t* create_thread_connect_to_all_ghi(const string addr, const string port);
static pthread_t* create_thread_connect(struct addrinfo *addr);
static void create_thread_sock_read_write(int fd);

void lookup(const string name, const string port, struct addrinfo **ai) {
  int rc;
  struct addrinfo hint = {AI_NUMERICSERV, AF_UNSPEC, SOCK_STREAM, IPPROTO_TCP, 0, NULL, NULL, NULL};
  switch ((rc = getaddrinfo(name, port, &hint, ai))) {
    case 0:
      break;
    case EAI_SYSTEM:
      perror("getaddrinfo");
      return;
    default:
      fprintf(stderr, "getaddrinfo failed: %d (EAI_%s)\n", rc,
              gai_strerror(rc));
      return;
  }
  if (!(*ai)) {
      fprintf(stderr, "%s: %s\n", name, "no results");
  }
}

static string *addr6_ifaces() {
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

static void addr6_on_all_ifaces(const string addr, const string port, const string *ifaces) {
    byte e[IFNAMSIZ + 64];
    let len = strlen(addr);
    while (*ifaces) {
        let if_len = strlen(*ifaces);
        strncpy(&e[1], addr, 44);
        strncpy(&e[len + 2], *ifaces, IFNAMSIZ);
        e[0] = '[';
        e[len + 1] = '%';
        e[len + 2 + if_len] = ']';
        e[len + 3 + if_len] = '\0';
        create_thread_connect_to_all_ghi(strdup(e), port);
        ++ifaces;
    }
}

static void* connect_to_all_ghi(void* p) {
    pthread_setname_np(pthread_self(), "connect_to_all_ghi");
    string *params = (string*)p;
    string addr = params[0];
    string port = params[1];
    kprintf("%s %s\n", addr, port);
    struct addrinfo *addrs = NULL;
    lookup(addr, port, &addrs);
    free(p);
    if (!addrs) {
        return NULL;
    }
    for (struct addrinfo *addrl = addrs; addrl; addrl = addrl->ai_next) {
        create_thread_connect(addrl);
    }
    usleep(8000 * 8000); // todo wait thraeds
    freeaddrinfo(addrs);
    return NULL;
}

static void* connect_to_addr(void* p) {
    pthread_setname_np(pthread_self(), "connect_to_addr");
    struct addrinfo *addr = (struct addrinfo*)p;
    int sockfd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
    if (sockfd < 0) {
        perror("socket");
        return NULL;
    }
    if (!connect(sockfd, addr->ai_addr, addr->ai_addrlen)) {
        perror("connect");
        return NULL;
    }
    fprintf(stderr, "Connected!");
    create_thread_sock_read_write(sockfd);
    return NULL;
}

static pthread_attr_t* THREAD_ATTR = NULL;

static void* sock_read(void* param) {
    int fd = (int)param;
    uint8_t buf[4096];
    int n;
    while (!(n = read(fd, buf, 4096))) {
        write(1, buf, n);
    }
    return NULL;
}

static void* sock_write(void* param) {
    int fd = (int)param;
    uint8_t buf[4096];
    int n;
    while (!(n = read(0, buf, 4096))) {
        write(fd, buf, n);
    }
    return NULL;
}

static void create_thread_sock_read_write(int fd) {
    pthread_t *thr = malloc(sizeof(pthread_t));
    pthread_t *thw = malloc(sizeof(pthread_t));
    int rc = 0;
    if ((rc = pthread_create(thr, THREAD_ATTR, sock_read, (void *)fd))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    if ((rc = pthread_create(thw, THREAD_ATTR, sock_write, (void *)fd))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    usleep(8000 * 8000); // todo wait thraeds
}

static pthread_t* create_thread_connect_to_all_ghi(const string addr, const string port) {
    // allocate mem space for threads structs
    pthread_t *th = malloc(sizeof(pthread_t));
    string *params = malloc(2 * sizeof(string));
    params[0] = addr;
    params[1] = port;
    int rc = 0;
    if ((rc = pthread_create(th, THREAD_ATTR, connect_to_all_ghi, (void *)params))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    return th;
}

static pthread_t* create_thread_connect(struct addrinfo *addr) {
    // allocate mem space for threads structs
    pthread_t *th = malloc(sizeof(pthread_t));
    int rc = 0;
    if ((rc = pthread_create(th, THREAD_ATTR, connect_to_addr, (void *)addr))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    return th;
}

int main(int argc, string argv[]) {
    if (argc below 3) {
        fprintf(stderr, "Usage: %s PORT HOST...\n", argv[0]);
        return EXIT_FAILURE;
    }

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
    THREAD_ATTR = &attr;


    let port = argv[1];
    // struct addrinfo *base_addrs = NULL;
    // struct addrinfo **ptr_addrs = &base_addrs;
    string *ifaces6 = NULL;
    foreach (a, string, argc - 2, &argv[2]) {
        if (startswith(*a, "fe80::")) {
            if (ifaces6 == NULL) {
                ifaces6 = addr6_ifaces();
            }
            addr6_on_all_ifaces(*a, port, ifaces6);
        } else {
            create_thread_connect_to_all_ghi(*a, port);
        }
        // while (*ptr_addrs) { ptr_addrs = &((*ptr_addrs)->ai_next); }
    }

    if (ifaces6 != NULL) {
        free(ifaces6);
    }

    usleep(8000 * 8000); // todo wait thraeds

     // destroy threads
    unassert(!pthread_attr_destroy(&attr));

    return EXIT_SUCCESS;
}
