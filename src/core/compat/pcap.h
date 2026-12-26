#pragma once
#include "pcap_stub.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char u_char;
typedef void (*pcap_handler)(u_char *, const struct pcap_pkthdr *, const u_char *);

struct pcap_if {
	struct pcap_if *next;
	char *name;
	char *description;
	void *addresses;
	unsigned flags;
};
typedef struct pcap_if pcap_if_t;

int pcap_findalldevs(pcap_if_t **alldevs, char *errbuf);
void pcap_freealldevs(pcap_if_t *alldevs);
pcap_t *pcap_open_live(const char *device, int snaplen, int promisc, int to_ms, char *errbuf);
void pcap_close(pcap_t *p);
int pcap_sendpacket(pcap_t *p, const unsigned char *buf, int size);
int pcap_dispatch(pcap_t *p, int cnt, pcap_handler callback, unsigned char *user);
int pcap_setnonblock(pcap_t *p, int nonblock, char *errbuf);
char *pcap_geterr(pcap_t *p);
void pcap_breakloop(pcap_t *p);

#ifdef __cplusplus
}
#endif
