#ifndef _COSMO_SOURCE
#define _COSMO_SOURCE
#endif
#include <cosmo.h>
#include <libc/assert.h>
#include <libc/atomic.h>
#include <libc/calls/calls.h>
#include <libc/calls/struct/sigaction.h>
#include <libc/calls/struct/sigset.h>
#include <libc/intrin/atomic.h>
#include <libc/sock/ifaddrs.h>
#include <libc/sock/in.h>
#include <libc/sock/sock.h>
#include <libc/sock/struct/sockaddr6.h>
#include <libc/stdalign.h>
#include <libc/sysv/consts/af.h>
#include <libc/sysv/consts/ipproto.h>
#include <libc/sysv/consts/shut.h>
#include <libc/sysv/consts/sig.h>
#include <libc/sysv/consts/sock.h>
#include <libc/thread/thread.h>
#include <libc/thread/thread2.h>
#include <third_party/musl/netdb.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#undef defer
#include "pretty.h"
#pragma GCC diagnostic pop

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define V2I(a) (int)(uintptr_t)(a)
#define I2V(a) (void *)(uintptr_t)(a)

// TODO better functions names
// TODO cli
// TODO veil
// TODO retry
// TODO mDns
// TODO add a license file

static pthread_t g_main_thread;
static atomic_bool g_lock = false; // global lock to have only one connected
static atomic_uintptr_t g_ifaddr6 =
    (uintptr_t)NULL; // global pointer for ifaces
static pthread_attr_t g_thread_attr;
static string *g_argv = NULL; // global arg ptr
static atomic_bool g_conn_closed = false;

struct fdt_info {
  int fd_in;
  int fd_out;
  pthread_t *other_thread;
};

static void *fd_transfer(void *param) {
  struct fdt_info *info = (struct fdt_info *)param;
  int fd_in = info->fd_in;
  int fd_out = info->fd_out;
  uint8_t buf[16384];
  int n, nw;
  sigset_t set;
  sigemptyset(&set);
  sigaddset(&set, SIGINT);
  pthread_sigmask(SIG_UNBLOCK, &set, NULL);
  n = 1;
  while (n && !atomic_load(&g_conn_closed)) {
    if ((n = read(fd_in, buf, 16384)) > 0) {
      while (((nw = write(fd_out, buf, n)) < n) && (nw >= 0)) {
        n -= nw;
      }
    }
    if ((n <= 0 || nw < 0) && errno != EAGAIN) {
      let _ =
          atomic_exchange_explicit(&g_conn_closed, true, memory_order_acquire);
      _ = _;
      break;
    }
  }
  pthread_kill(*(info->other_thread), SIGINT); // signal other
  return NULL;
}

static void create_one_thread_sock_read_write(int fd) {
  if (atomic_exchange_explicit(&g_lock, true,
                               memory_order_acquire)) { // already connected
    return;
  }

  pthread_t thr;
  pthread_t thw;

  struct fdt_info ir = {fd, 1, &thw};
  struct fdt_info iw = {0, fd, &thr};

  int rc = 0;
  if ((rc = pthread_create(&thr, &g_thread_attr, fd_transfer, (void *)(&ir)))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
  if ((rc = pthread_create(&thw, &g_thread_attr, fd_transfer, (void *)(&iw)))) {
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

static void *timeout_func(void *p) {
  void **params = (void **)p;

  pthread_t th = *((pthread_t *)params[0]);
  uint microsecond = atomic_exchange_explicit((atomic_uint *)params[1], 0,
                                              memory_order_acquire);
  pthread_setname_np(pthread_self(), "timeoutfunc");
  usleep(microsecond);
  // pthread_kill(th, SIGINT); // get out of syscalls
  pthread_cancel(th); // cancel thread
  return NULL;
}

static pthread_t timeout_set(uint microsecond) {
  int rc;
  pthread_t th, sth;
  atomic_uint microsecond_atom = microsecond;
  void *params[2];

  sth = pthread_self();
  params[0] = &sth;
  params[1] = (void *)&microsecond_atom;
  if ((rc = pthread_create(&th, &g_thread_attr, timeout_func,
                           (void *)(params)))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
  // wait till thread as copied params
  while (atomic_load(&microsecond_atom)) {
    usleep(10);
  }
  pthread_detach(th); // no need to join the timeout thread
  return th;
}

static void timeout_cancel(pthread_t timeout_th) {
  int rc;
  if ((rc = pthread_cancel(timeout_th))) {
    fprintf(stderr, "pthread_cancel failed: %s\n", strerror(rc));
    exit(1);
  }
}

static void *connect_to_addr(void *p) {
  pthread_t tth = pthread_self();
  pthread_setname_np(tth, "connect2addr");
  struct addrinfo *addr = (struct addrinfo *)p;
  int sockfd = socket(addr->ai_family, addr->ai_socktype, addr->ai_protocol);
  if (sockfd < 0) {
    perror("socket");
    return NULL;
  }
  // pthread_cleanup_push(&shutdown, sockfd); // defer
  pthread_cleanup_push((void (*)(void *))(uintptr_t)(&close),
                       (void *)(uintptr_t)(sockfd)); // defer
  pthread_t timeout_th = timeout_set(1000 * 2000);
  if (connect(sockfd, addr->ai_addr, addr->ai_addrlen)) {
    // connect error
    timeout_cancel(timeout_th);
    pthread_exit(NULL); // call deferred handlers
    return NULL;
  }
  // connect success
  timeout_cancel(timeout_th);
  create_one_thread_sock_read_write(sockfd);
  pthread_cleanup_pop(1);
  pthread_exit(NULL); // call deferred handlers
  return NULL;
}

static void lookup(const string name, const string port, struct addrinfo **ai) {
  int rc;
  struct addrinfo hint = {
      AI_NUMERICSERV, AF_UNSPEC, SOCK_STREAM, IPPROTO_TCP, 0, NULL, NULL, NULL};

  pthread_t timeout_th = timeout_set(1000 * 2000);
  switch ((rc = getaddrinfo(name, port, &hint, ai))) {
  case 0:
    if (!(*ai)) {
      fprintf(stderr, "%s: %s\n", name, "empty set");
    }
    timeout_cancel(timeout_th);
    return; // success
    break;
  case EAI_SYSTEM:
    perror("getaddrinfo");
    break;
  default:
    // fprintf(stderr, "getaddrinfo failed: %d (EAI_%s)\n", rc,
    // gai_strerror(rc));
    break;
  }
  // error
  timeout_cancel(timeout_th);
  pthread_exit(NULL); // call deferred handlers
}

static void *connect_to_all_linklocal6_s(void *p);

static void *connect_to_all_ghi(void *p) {
  pthread_setname_np(pthread_self(), "connect2allghi");
  string addr = (string)g_argv[(uintptr_t)p & 0xffff];
  string port = (string)g_argv[((uintptr_t)p >> 16) & 0xffff];
  struct addrinfo *addrs = NULL;
  lookup(addr, port, &addrs);
  if (!addrs) {
    return NULL;
  }
  let rc = 0;
  let thcount = 0;
  let stride = 0;
  void *func = NULL;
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
    func = connect_to_addr;
    if (addrl->ai_family == AF_INET6 && IN6_IS_ADDR_LINKLOCAL(addrl->ai_addr)) {
      func = connect_to_all_linklocal6_s;
    }
    if ((rc = pthread_create(th, &g_thread_attr, func, (void *)addrl))) {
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

static void connect_to_all_linklocal6(struct in6_addr *addr, uint16_t port) {
  pthread_setname_np(pthread_self(), "connect2allll");

  struct ifaddrs *ifaddr6 = (struct ifaddrs *)atomic_load(&g_ifaddr6);
  if (ifaddr6 == NULL) {
    if (getifaddrs(&ifaddr6) == -1) {
      perror("getifaddrs");
      return;
    }
    atomic_exchange_explicit(&g_ifaddr6, (uintptr_t)ifaddr6,
                             memory_order_acquire);
  }

  struct addrinfo *addrl;
  let rc = 0;
  let thcount = 0;
  let stride = 0;
  void *ret = NULL;
  uintptr_t bptr = (uintptr_t)NULL;

  while (ifaddr6) {
    if (ifaddr6->ifa_addr->sa_family != AF_INET6 ||
        !IN6_IS_ADDR_LINKLOCAL(
            &((struct sockaddr_in6 *)ifaddr6->ifa_addr)->sin6_addr)) {
      ifaddr6 = ifaddr6->ifa_next;
      continue;
    }
    if (bptr and !stride) {
      ret = alloca(sizeof(pthread_t) + sizeof(struct addrinfo) +
                   sizeof(struct sockaddr_in6));
      stride = (uintptr_t)bptr - (uintptr_t)ret;
      bptr = (uintptr_t)ret;
      ret = NULL;
    } else {
      bptr = (uintptr_t)alloca(sizeof(pthread_t) + sizeof(struct addrinfo) +
                               sizeof(struct sockaddr_in6));
    }
    addrl = (struct addrinfo *)(bptr + sizeof(pthread_t));
    addrl->ai_family = AF_INET6;
    addrl->ai_socktype = SOCK_STREAM;
    addrl->ai_protocol = IPPROTO_TCP;
    addrl->ai_addrlen = sizeof(struct sockaddr_in6);
    addrl->ai_addr =
        (struct sockaddr *)(bptr + sizeof(pthread_t) + sizeof(struct addrinfo));
    memcpy(addrl->ai_addr, ifaddr6->ifa_addr, addrl->ai_addrlen);
    memcpy(&(((struct sockaddr_in6 *)addrl->ai_addr)->sin6_addr), addr,
           sizeof(struct in6_addr));
    ((struct sockaddr_in6 *)addrl->ai_addr)->sin6_port = port;
    if ((rc = pthread_create((pthread_t *)bptr, &g_thread_attr, connect_to_addr,
                             (void *)addrl))) {
      fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
      exit(1);
    }
    thcount += 1;
    ifaddr6 = ifaddr6->ifa_next;
  }
  thcount -= 1;
  while (thcount >= 0) {
    pthread_t *thid = (pthread_t *)(bptr + thcount * stride);
    if (pthread_join(*thid, &ret) < 0) {
      perror("join");
    }
    thcount -= 1;
  }

  struct ifaddrs *ifaddr6_new = (struct ifaddrs *)atomic_load(&g_ifaddr6);
  if (ifaddr6_new != ifaddr6) {
    freeifaddrs(ifaddr6);
  }
}

static void *connect_to_all_linklocal6_s(void *p) {
  struct addrinfo *addrl = (struct addrinfo *)p;

  connect_to_all_linklocal6(
      &(((struct sockaddr_in6 *)addrl->ai_addr)->sin6_addr),
      (((struct sockaddr_in6 *)addrl->ai_addr)->sin6_port));
  return NULL;
}

static void *connect_to_all_linklocal6_ap(void *p) {
  string addr = (string)g_argv[(uintptr_t)p & 0xffff];
  string port = (string)g_argv[((uintptr_t)p >> 16) & 0xffff];

  struct in6_addr caddr;
  inet_pton(AF_INET6, addr, &(caddr));
  uint16_t iport = htons(atoi(port));

  connect_to_all_linklocal6(&caddr, iport);
  return NULL;
}

static void *connect_to_all_mac_addr(void *p) {
  string mac = (string)g_argv[(uintptr_t)p & 0xffff];
  string port = (string)g_argv[((uintptr_t)p >> 16) & 0xffff];
  uint16_t iport = htons(atoi(port));

  char *ul_flip = "23016745AB89EFCD";
  int bflip_idx = (mac[1] >= '0' && mac[1] <= '9') ? mac[1] - '0'
                                                   : (mac[1] & 0xDF) - 'A' + 10;
  if (bflip_idx >= 16)
    return NULL; // invalid mac
  char addr[] = {'F',     'E',     '8',     '0',
                 ':',     ':',     mac[0],  ul_flip[bflip_idx],
                 mac[3],  mac[4],  ':',     mac[6],
                 mac[7],  'F',     'F',     ':',
                 'F',     'E',     mac[9],  mac[10],
                 ':',     mac[12], mac[13], mac[15],
                 mac[16], '\0'};

  struct in6_addr caddr;
  inet_pton(AF_INET6, addr, &(caddr));
  connect_to_all_linklocal6(&caddr, iport);

  addr[7] = mac[1]; // try without the flip
  inet_pton(AF_INET6, addr, &(caddr));
  connect_to_all_linklocal6(&caddr, iport);
  return NULL;
}

static void create_thread_and_connect(pthread_t *th, uint16_t addr_idx,
                                      uint16_t port_idx) {
  string s = g_argv[addr_idx];
  void *func = connect_to_all_ghi;
  if (startswith(s, "fe80:")) {
    func = connect_to_all_linklocal6_ap;
  } else if (((strlen(s) == 17) &&
              ((s[2] == '-' && s[5] == '-' && s[8] == '-' && s[11] == '-' &&
                s[14] == '-') ||
               (s[2] == ':' && s[5] == ':' && s[8] == ':' && s[11] == ':' &&
                s[14] == ':')))) {
    func = connect_to_all_mac_addr;
  }

  uintptr_t params = (port_idx << 16) | addr_idx;

  int rc = 0;
  if ((rc = pthread_create(th, &g_thread_attr, func, (void *)params))) {
    fprintf(stderr, "pthread_create failed: %s\n", strerror(rc));
    exit(1);
  }
}

static void sig_handler(int signo) {
  if (pthread_equal(pthread_self(), g_main_thread)) {
    _exit(128 + signo); // Exit with standard signal exit code
  }
  // else: no-op, just interrupt blocking calls like read()
}

int main(int argc, string argv[]) {
  g_main_thread = pthread_self();
  g_argv = argv;
  if (argc below 3) {
    fprintf(stderr, "Usage: %s PORT HOST...\n", argv[0]);
    return EXIT_FAILURE;
  }

  // ShowCrashReports();

  // __pledge_mode = PLEDGE_PENALTY_RETURN_EPERM;  // c. greenbean --strace
  // unveil("/dev/null", "rw");
  // unveil("/proc/net", "r"); // should automatically added by pledge
  // unveil(0, 0);
  // pledge("stdio rpath inet dns", 0);

  sigset_t block;
  sigemptyset(&block);
  sigaddset(&block, SIGPIPE);
  sigaddset(&block, SIGHUP);
  sigaddset(&block, SIGQUIT);
  struct sigaction sa;
  sa.sa_handler = sig_handler;
  sigemptyset(&sa.sa_mask);
  sa.sa_flags = 0; // <- no SA_RESTART
  sigaction(SIGINT, &sa, NULL);

  unassert(!pthread_attr_init(&g_thread_attr));
  unassert(!pthread_attr_setstacksize(&g_thread_attr, 65536 - getpagesize()));
  unassert(!pthread_attr_setguardsize(&g_thread_attr, getpagesize()));
  unassert(!pthread_attr_setsigmask_np(&g_thread_attr, &block));
  unassert(!pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, 0));

  pthread_t threads[argc - 2];

  size_t j = 0;
  for (let i = 2; i < argc; i++) {
    create_thread_and_connect(&threads[j], i, 1);
    j += 1;
  }

  // join threads
  void *ret = NULL;
  foreach (th, pthread_t, j, threads) {
    if (pthread_join(*th, &ret) < 0) {
      perror("join");
    }
  }
  // destroy threads
  unassert(!pthread_attr_destroy(&g_thread_attr));

  struct ifaddrs *ifaddr6 = (struct ifaddrs *)(atomic_load(&g_ifaddr6));
  if (ifaddr6) {
    freeifaddrs(ifaddr6);
  }

  if (atomic_exchange_explicit(&g_lock, true, memory_order_acquire)) {
    return EXIT_SUCCESS;
  }
  return EXIT_FAILURE;
}
