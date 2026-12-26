#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct pcap pcap_t;
typedef struct pcap_if pcap_if_t;
typedef struct pcap_addr pcap_addr_t;

struct pcap_pkthdr {
	unsigned ts_sec;
	unsigned ts_usec;
	unsigned caplen;
	unsigned len;
};

#define PCAP_ERRBUF_SIZE 256
#define PCAP_OPENFLAG_PROMISCUOUS 1

#ifdef __cplusplus
}
#endif
