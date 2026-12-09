/*
 * oshw_mac_linux_rawsock.c -- TEST ONLY: the port-internal MAC interface
 * (oshw/f2838x_cm/oshw_mac.h) on a Linux AF_PACKET socket, so that the
 * port's SOEM-facing files (nicdrv.c, oshw.c) and the application
 * (cm_slaveinfo/ecat_app.c) can run unmodified on a Linux host against a
 * simulated slave on a veth pair. Never part of a CM image.
 *
 * Socket set-up as upstream oshw/linux/nicdrv.c (SOEM v2.0.1): SOCK_RAW
 * bound to EtherType 0x88A4 on one interface, so only EtherCAT frames are
 * received and our own transmissions are not looped back.
 *
 * Safety (test bench rules): the interface comes from CMPORT_IFNAME; "end0"
 * and every interface with a /sys/class/net/<if>/device link (= a physical
 * NIC) are refused. Run it inside a network namespace on a veth.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netpacket/packet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "oshw_mac.h"

#define ETH_P_ECAT_HOST 0x88A4

static int s_sock = -1;

int oshw_mac_init(const uint8_t *mac_address)
{
   const char *ifn = getenv("CMPORT_IFNAME");
   char path[128];
   struct stat st;
   struct ifreq ifr;
   struct sockaddr_ll sll;

   (void)mac_address;
   if ((ifn == NULL) || (ifn[0] == '\0') || (strlen(ifn) >= IFNAMSIZ))
   {
      fprintf(stderr, "oshw_mac_init: set CMPORT_IFNAME to a veth inside a netns\n");
      return -1;
   }
   if (strcmp(ifn, "end0") == 0)
   {
      fprintf(stderr, "oshw_mac_init: refusing end0\n");
      return -1;
   }
   snprintf(path, sizeof(path), "/sys/class/net/%s/device", ifn);
   if (stat(path, &st) == 0)
   {
      fprintf(stderr, "oshw_mac_init: %s is a physical NIC, refusing\n", ifn);
      return -1;
   }
   s_sock = socket(PF_PACKET, SOCK_RAW, htons(ETH_P_ECAT_HOST));
   if (s_sock < 0)
   {
      perror("socket");
      return -1;
   }
   memset(&ifr, 0, sizeof(ifr));
   strncpy(ifr.ifr_name, ifn, IFNAMSIZ - 1);
   if (ioctl(s_sock, SIOCGIFINDEX, &ifr) < 0)
   {
      perror("SIOCGIFINDEX");
      close(s_sock);
      s_sock = -1;
      return -1;
   }
   memset(&sll, 0, sizeof(sll));
   sll.sll_family = AF_PACKET;
   sll.sll_ifindex = ifr.ifr_ifindex;
   sll.sll_protocol = htons(ETH_P_ECAT_HOST);
   if (bind(s_sock, (struct sockaddr *)&sll, sizeof(sll)) < 0)
   {
      perror("bind");
      close(s_sock);
      s_sock = -1;
      return -1;
   }
   return 0;
}

int oshw_mac_send(const void *frame, size_t len)
{
   ssize_t r = send(s_sock, frame, len, 0);
   return (r < 0) ? -1 : (int)r;
}

int oshw_mac_recv(void *buffer, size_t buffer_length)
{
   ssize_t r = recv(s_sock, buffer, buffer_length, MSG_DONTWAIT);
   if (r < 0)
   {
      return ((errno == EAGAIN) || (errno == EWOULDBLOCK)) ? 0 : -1;
   }
   return (int)r;
}

void oshw_mac_close(void)
{
   if (s_sock >= 0)
   {
      close(s_sock);
      s_sock = -1;
   }
}
