// The Windows side of library/pocketpost.c when it is tested on a PC.
#include <stdlib.h>
static inline int test_port(void) { const char *p = getenv("POCKETPOST_PORT"); return p ? atoi(p) : 4950; }     // so both halves of the tests can run at once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <direct.h>
#define poll WSAPoll
#define SHUT_WR SD_SEND
#define closesock closesocket
#define make_dir(p) _mkdir(p)
#define PP_SD "sd"
extern u8 fake_linear[];
#define PP_LINEAR ((void *)fake_linear)
static bool would_wait(void) { return WSAGetLastError() == WSAEWOULDBLOCK; }
static void no_waiting(int fd) { u_long on = 1; ioctlsocket(fd, FIONBIO, &on); }
