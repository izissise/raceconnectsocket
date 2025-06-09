#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#endif
#include <arpa/inet.h>
#include <assert.h>
#include <cosmo.h>
#include <ifaddrs.h>
#include <libc/atomic.h>
#include <libc/calls/calls.h>
#include <libc/sock/sock.h>
#include <libc/stdalign.h>
#include <libc/sysv/consts/af.h>
#include <libc/thread/thread.h>
#include <netdb.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/types.h>

#include "pretty.h"

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define V2I(a) (int)(uintptr_t)(a)
#define I2V(a) (void *)(uintptr_t)(a)

// TODO no malloc
// TODO rename functions
// TODO cli

atomic_uint g_lock = false; // global lock to have only one connected
static pthread_attr_t g_thread_attr;

void lookup(const string name, const string port, struct addrinfo **ai) {
  int rc;
  struct addrinfo hint = {
      AI_NUMERICSERV, AF_UNSPEC, SOCK_STREAM, IPPROTO_TCP, 0, NULL, NULL, NULL};
  switch ((rc = getaddrinfo(name, port, &hint, ai))) {
  case 0:
    break;
  case EAI_SYSTEM:
    perror("getaddrinfo");
    return;
  default:
    fprintf(stderr, "getaddrinfo failed: %d (EAI_%s)\n", rc, gai_strerror(rc));
    return;
  }
  if (!(*ai)) {
    fprintf(stderr, "%s: %s\n", name, "no results");
  }
}

static void *sock_read(void *param) {
  int fd = V2I(param);
  uint8_t buf[4096];
  int n, nw;
  while ((n = read(fd, buf, 4096))) {
    while (((nw = write(1, buf, n)) < n) && (nw >= 0)) {
      n -= nw;
    }
  }
  return NULL;
}

static void *sock_write(void *param) {
  int fd = V2I(param);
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
  if (atomic_exchange_explicit(&g_lock, true,
                               memory_order_acquire)) { // already connected
    return;
  }

  pthread_t thr;
  pthread_t thw;
  int rc = 0;
  if ((rc = pthread_create(&thr, &g_thread_attr, sock_read, I2V(fd)))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
  if ((rc = pthread_create(&thw, &g_thread_attr, sock_write, I2V(fd)))) {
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

static void *connect_to_addr(void *p) {
  pthread_setname_np(pthread_self(), "connect2addr");
  struct addrinfo *addr = (struct addrinfo *)p;
  int sockfd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
  if (sockfd < 0) {
    perror("socket");
    return NULL;
  }
  if (connect(sockfd, addr->ai_addr, addr->ai_addrlen)) {
    perror("connect");
    return NULL;
  }
  create_one_thread_sock_read_write(sockfd);
  // shutdown(sockfd);
  close(sockfd);
  return NULL;
}

static void *connect_to_all_ghi(void *p) {
  pthread_setname_np(pthread_self(), "connect2allghi");
  string *params = (string *)p;
  string addr = params[0];
  string port = params[1];
  struct addrinfo *addrs = NULL;
  lookup(addr, port, &addrs);
  free(p);
  if (!addrs) {
    return NULL;
  }
  let rc = 0;
  let thcount = 0;
  let stride = 0;
  void *ret = NULL;
  pthread_t *th = NULL;
  for (struct addrinfo *addrl = addrs; addrl; addrl = addrl->ai_next) {
    if (th and !stride) {
      ret = alloca(sizeof(pthread_t));
      stride = (uintptr_t)th - (uintptr_t)ret;
      th = ret;
      ret = NULL;
    } else {
      th = alloca(sizeof(pthread_t));
    }
    if ((rc = pthread_create(th, &g_thread_attr, connect_to_addr,
                             (void *)addrl))) {
      fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
      exit(1);
    }
    thcount += 1;
  }
  thcount -= 1;
  while (thcount >= 0) {
    pthread_t *thid = (pthread_t *)(((uint8_t *)th) + thcount * stride);
    if (pthread_join(*thid, &ret) < 0) {
      perror("join");
    }
    thcount -= 1;
  }
  freeaddrinfo(addrs);
  return NULL;
}

static void *connect_to_all_linklocal6(void *p) {
  pthread_setname_np(pthread_self(), "connect2allll");
  string *params = (string *)p;
  struct ifaddrs *ifaddr6 = (struct addrinfo *)params[0];
  string addr = params[1];
  string port = params[2];
  struct addrinfo *addrl;
  let rc = 0;
  let thcount = 0;
  let stride = 0;
  void *ret = NULL;
  pthread_t *th = NULL;

  while (ifaddr6) {
    if (ifaddr6->ifa_addr->sa_family != AF_INET6 /* or not link_local */) {
      ifaddr6 = ifaddr6->ifa_next;
      continue;
    }
    if (th and !stride) {
      ret = alloca(sizeof(pthread_t) + sizeof(struct addrinfo) +
                   sizeof(struct sockaddr_in6));
      stride = (uintptr_t)th - (uintptr_t)ret;
      ret = NULL;
      th = ret;
    } else {
      th = alloca(sizeof(pthread_t) + sizeof(struct addrinfo) +
                  sizeof(struct sockaddr_in6));
    }
    addrl = (struct addrinfo *)(uint8_t *)th + sizeof(pthread_t);
    addrl->ai_family = AF_INET6;
    addrl->ai_socktype = SOCK_STREAM;
    addrl->ai_protocol = IPPROTO_TCP;
    addrl->ai_addrlen = sizeof(struct sockaddr_in6);
    addrl->ai_addr = (struct sockaddr *)(uint8_t *)th + sizeof(pthread_t) +
                     sizeof(struct addrinfo);
    memcpy(addrl->ai_addr, ifaddr6->ifa_addr, addrl->ai_addrlen);
    ((struct sockaddr_in6 *)addrl->ai_addr)->sin6_port = atoi(port);
    ((struct sockaddr_in6 *)addrl->ai_addr)->sin6_addr =
        XXX; // TODO target addr
    if ((rc = pthread_create(th, &g_thread_attr, connect_to_addr,
                             (void *)addrl))) {
      fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
      exit(1);
    }
    thcount += 1;
    ifaddr6 = ifaddr6->ifa_next;
  }
  thcount -= 1;
  while (thcount >= 0) {
    pthread_t *thid = (pthread_t *)(((uint8_t *)th) + thcount * stride);
    if (pthread_join(*thid, &ret) < 0) {
      perror("join");
    }
    thcount -= 1;
  }
  return NULL;
}

static void create_thread_connect_to_all_linklocal6(pthread_t *th,
                                                    struct ifaddrs *ifaddr6,
                                                    const string addr,
                                                    const string port) {
  // allocate mem space for threads structs
  string *params = malloc(3 * sizeof(void *));
  params[0] = (void *)ifaddr6;
  params[1] = (void *)addr;
  params[2] = (void *)port;
  int rc = 0;
  if ((rc = pthread_create(th, &g_thread_attr, connect_to_all_linklocal6,
                           (void *)params))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
}

static void create_thread_connect_to_all_ghi(pthread_t *th, const string addr,
                                             const string port) {
  // allocate mem space for threads structs
  string *params = malloc(2 * sizeof(string));
  params[0] = addr;
  params[1] = port;
  int rc = 0;
  if ((rc = pthread_create(th, &g_thread_attr, connect_to_all_ghi,
                           (void *)params))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
}

int main(int argc, string argv[]) {
  if (argc below 3) {
    fprintf(stderr, "Usage: %s PORT HOST...\n", argv[0]);
    return EXIT_FAILURE;
  }

  ShowCrashReports();

  // __pledge_mode = PLEDGE_PENALTY_RETURN_EPERM;  // c. greenbean --strace
  // unveil("/dev/null", "rw");
  // unveil("/proc/net", "r"); // should automatically added by pledge
  // unveil(0, 0);
  // pledge("stdio rpath inet dns", 0);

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

  pthread_t threads[argc - 2];

  struct ifaddrs *ifaddr6 = NULL;

  let i = 0;
  foreach (a, string, argc - 2, &argv[2]) {
    if (startswith(*a, "fe80::")) {
      if (ifaddr6 == NULL) {
        if (getifaddrs(&ifaddr6) == -1) {
          perror("getifaddrs");
          exit(EXIT_FAILURE);
        }
      }
      create_thread_connect_to_all_linklocal6(&threads[i], ifaddr6, *a, port);
    } else {
      create_thread_connect_to_all_ghi(&threads[i], *a, port);
    }
    i += 1;
  }

  // join threads
  void *ret = NULL;
  foreach (th, pthread_t, i, threads) {
    if (pthread_join(*th, &ret) < 0) {
      perror("join");
    }
  }

  // destroy threads
  unassert(!pthread_attr_destroy(&g_thread_attr));

  if (ifaddr6) {
    freeifaddrs(ifaddr6);
  }

  if (atomic_exchange_explicit(&g_lock, true, memory_order_acquire)) {
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
