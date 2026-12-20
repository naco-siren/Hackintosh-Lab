#ifndef MELFAS_TRACKPAD_SHARED_H
#define MELFAS_TRACKPAD_SHARED_H

#include <stdint.h>

/* One contact from the Melfas panel. x/y are logical coordinates, 0..4095.
 * down is the tip bit. A slot whose tip just went to 0 is still kept, so the
 * trackpad sees the lift. */

#define MELFAS_TRACKPAD_MAX_CONTACTS 5
#define MELFAS_TRACKPAD_SERVICE "MelfasTrackpad"

#pragma pack(push, 1)
typedef struct {
    uint8_t id;
    uint8_t down;
    uint16_t x;
    uint16_t y;
} MelfasTrackpadContact;

typedef struct {
    uint8_t count;
    uint8_t reserved[3];
    MelfasTrackpadContact contacts[MELFAS_TRACKPAD_MAX_CONTACTS];
} MelfasTrackpadFrame;
#pragma pack(pop)

#endif
