#pragma once
#include <stdint.h>

/* Windows 兩種指標寬度使用相同的 MIB 列佈局。此處共用宿主及常駐客體的初始化邏輯。 */
enum { netio_ip_interface_size=168, netio_unicast_size=80, netio_forward_size=104 };

static inline void netio_initialize_ip_interface(uint8_t *row) {
    for(unsigned i=0;i<netio_ip_interface_size;i++)row[i]=0;
}

static inline void netio_initialize_unicast(uint8_t *row) {
    for(unsigned i=0;i<netio_unicast_size;i++)row[i]=0;
    row[44]=16; /* IpPrefixOriginUnchanged */
    row[48]=16; /* IpSuffixOriginUnchanged */
    for(unsigned i=52;i<60;i++)row[i]=0xff; /* ValidLifetime、PreferredLifetime */
    row[60]=0xff; /* OnLinkPrefixLength */
}

static inline void netio_initialize_forward(uint8_t *row) {
    for(unsigned i=0;i<netio_forward_size;i++)row[i]=0;
    row[72]=0xff; /* SitePrefixLength */
    for(unsigned i=76;i<92;i++)row[i]=0xff; /* 兩個存活時間、Metric、Protocol */
    for(unsigned i=92;i<96;i++)row[i]=1; /* Loopback、AutoconfigureAddress、Publish、Immortal */
}
