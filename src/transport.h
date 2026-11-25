#pragma once
#include <obs-module.h>

#ifdef __cplusplus
extern "C" {
#endif

extern struct obs_output_info rtmp_output_info;

enum dd_packet_kind { DD_GAMEPLAY, DD_GENERATED, DD_VIDEO_HEADER };
enum dd_submit_result { DD_SUBMITTED, DD_TRANSPORT_INACTIVE, DD_TRANSPORT_FULL };

enum dd_submit_result dd_rtmp_submit(void *transport, struct encoder_packet *packet, enum dd_packet_kind kind,
                                     bool protect);
void dd_rtmp_discard(void *transport);
bool dd_rtmp_ready(void *transport);

#ifdef __cplusplus
}
#endif
