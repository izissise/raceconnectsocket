#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#include <libc/sock/sock.h>
#include <libc/thread/thread.h>
#endif
#include <libc/calls/calls.h>
#include <libc/sysv/consts/af.h>
#include <libc/atomic.h>
#include <assert.h>
#include <cosmo.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <sys/types.h>
#include <ifaddrs.h>
#include <stdatomic.h>
#include <arpa/inet.h>

#include "pretty.h"

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define MAX_IFACES 16

// TODO no malloc
// TODO rename functions
// TODO cli
// TODO rename project

atomic_uint g_lock = 0; // global lock to have only one connected
static pthread_attr_t g_thread_attr;

static pthread_t* create_thread_connect_to_all_ghi(const string addr, const string port);
static pthread_t* create_thread_connect(struct addrinfo *addr);
static void create_one_thread_sock_read_write(int fd);

static inline int v2i(void *a) {
    return (int)a;
}

static inline void* i2v(int a) {
    return (void*)a;
}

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

static string *addr6_ifaces(string *arr) {
    struct ifaddrs *ifaddr;
    if (getifaddrs(&ifaddr) == -1) {
        perror("getifaddrs");
        exit(EXIT_FAILURE);
    }
    struct ifaddrs *ifaces = ifaddr;
    let i = 0;
    while (ifaces && arr[i]) {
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
                strncpy(arr[i], ifaces->ifa_name, IFNAMSIZ);
                ++i;
            }
        }
        ifaces = ifaces->ifa_next;
    }
    arr[i] = NULL;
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
    pthread_setname_np(pthread_self(), "connect2allghi");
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
    pthread_setname_np(pthread_self(), "connect2addr");
    struct addrinfo *addr = (struct addrinfo*)p;
    int sockfd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
    if (sockfd < 0) {
        perror("socket");
        return NULL;
    }
    if (connect(sockfd, addr->ai_addr, addr->ai_addrlen)) {
        perror("connect");
        return NULL;
    }
    fprintf(stderr, "Connected!");
    create_one_thread_sock_read_write(sockfd);
    // shutdown(sockfd);
    close(sockfd);
    return NULL;
}

static void* sock_read(void* param) {
    int fd = v2i(param);
    uint8_t buf[4096];
    int n, nw;
    while ((n = read(fd, buf, 4096))) {
        while (((nw = write(1, buf, n)) < n) && (nw >= 0)) {
            n -= nw;
        }
    }
    return NULL;
}

static void* sock_write(void* param) {
    int fd = v2i(param);
    uint8_t buf[4096];
    int n, nw;
    while ((n = read(0, buf, 4096))) {
        while (((nw = write(fd, buf, n)) < n) && (nw >= 0)) {
            n -= nw;
        }
    }
    return NULL;
}



static void create_one_thread_sock_read_write(int fd) {
    if (atomic_exchange_explicit(&g_lock, 1, memory_order_acquire) > 0) { // already connected
        return;
    }

    fprintf(stderr, "Read write on %d\n", fd);
    pthread_t thr;
    pthread_t thw;
    int rc = 0;
    if ((rc = pthread_create(&thr, &g_thread_attr, sock_read, i2v(fd)))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    if ((rc = pthread_create(&thw, &g_thread_attr, sock_write, i2v(fd)))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    void *ret = NULL;
    if (pthread_join(thr, &ret) < 0) {
        perror("join");
    }
    if (pthread_join(thw, &ret) < 0) {
        perror("join");
    }
}

static pthread_t* create_thread_connect_to_all_ghi(const string addr, const string port) {
    // allocate mem space for threads structs
    pthread_t *th = malloc(sizeof(pthread_t));
    string *params = malloc(2 * sizeof(string));
    params[0] = addr;
    params[1] = port;
    int rc = 0;
    if ((rc = pthread_create(th, &g_thread_attr, connect_to_all_ghi, (void *)params))) {
        fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
        exit(1);
    }
    return th;
}

static pthread_t* create_thread_connect(struct addrinfo *addr) {
    // allocate mem space for threads structs
    pthread_t *th = malloc(sizeof(pthread_t));
    int rc = 0;
    if ((rc = pthread_create(th, &g_thread_attr, connect_to_addr, (void *)addr))) {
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
    unassert(!pthread_attr_init(&g_thread_attr));
    unassert(!pthread_attr_setstacksize(&g_thread_attr, 65536 - getpagesize()));
    unassert(!pthread_attr_setguardsize(&g_thread_attr, getpagesize()));
    unassert(!pthread_attr_setsigmask_np(&g_thread_attr, &block));
    unassert(!pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, 0));

    let port = argv[1];

    string ifaces[(MAX_IFACES + 1) * sizeof(string)];
    ifaces[MAX_IFACES] = NULL;
    char ifaces_names[MAX_IFACES * (IFNAMSIZ + 1)];
    for (let i = 0; i < MAX_IFACES; i++) {
        ifaces[i] = &ifaces_names[i * (IFNAMSIZ + 1)];
    }
    string *ifaces6 = NULL;
    foreach (a, string, argc - 2, &argv[2]) {
        if (startswith(*a, "fe80::")) {
            if (ifaces6 == NULL) {
                ifaces6 = addr6_ifaces(ifaces);
            }
            addr6_on_all_ifaces(*a, port, ifaces6);
        } else {
            create_thread_connect_to_all_ghi(*a, port);
        }
    }

    usleep(8000 * 8000); // todo wait thraeds

     // destroy threads
    unassert(!pthread_attr_destroy(&g_thread_attr));

    return EXIT_SUCCESS;
}
