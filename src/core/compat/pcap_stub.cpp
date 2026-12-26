#include "pcap_stub.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/types.h>

extern "C" {

int ftruncate(int fd, off_t length)
{
	off_t current = lseek(fd, 0, SEEK_CUR);
	if (current < 0)
		return -1;
	if (lseek(fd, length, SEEK_SET) < 0)
		return -1;
	if (lseek(fd, current, SEEK_SET) < 0)
		return -1;
	return 0;
}


int pcap_findalldevs(pcap_if_t **alldevs, char *errbuf)
{
	if (alldevs)
		*alldevs = NULL;
	if (errbuf)
		snprintf(errbuf, PCAP_ERRBUF_SIZE, "libpcap is not available on PSP");
	return -1;
}

void pcap_freealldevs(pcap_if_t *alldevs)
{
	(void)alldevs;
}

pcap_t *pcap_open_live(const char *device, int snaplen, int promisc, int to_ms, char *errbuf)
{
	(void)device;
	(void)snaplen;
	(void)promisc;
	(void)to_ms;
	if (errbuf)
		snprintf(errbuf, PCAP_ERRBUF_SIZE, "libpcap is not available on PSP");
	return NULL;
}

void pcap_close(pcap_t *p)
{
	(void)p;
}

int pcap_sendpacket(pcap_t *p, const unsigned char *buf, int size)
{
	(void)p;
	(void)buf;
	(void)size;
	return -1;
}

int pcap_dispatch(pcap_t *p, int cnt, void *callback, unsigned char *user)
{
	(void)p;
	(void)cnt;
	(void)callback;
	(void)user;
	return 0;
}

int pcap_setnonblock(pcap_t *p, int nonblock, char *errbuf)
{
	(void)p;
	(void)nonblock;
	(void)errbuf;
	return 0;
}

char *pcap_geterr(pcap_t *p)
{
	(void)p;
	static char msg[] = "pcap stub";
	return msg;
}

void pcap_breakloop(pcap_t *p)
{
	(void)p;
}

}
