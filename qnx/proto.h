/* Messages between the Pulsekeeper processes (QNX native message passing). */
#ifndef PK_PROTO_H
#define PK_PROTO_H

#include <stdint.h>
#include <sys/iomsg.h>

#define PK_NAME "pulsekeeper"           /* name_attach() path: /dev/name/local/pulsekeeper */
#define PK_PULSE_TICK (_PULSE_CODE_MINAVAIL + 0)

#define PK_CTRL_PRIO 60                 /* control loop: above every normal application */
#define PK_SENSOR_PRIO 50               /* sensor driver */
#define PK_RESMGR_PRIO 15               /* /dev/pump: commands and status are not time-critical */

enum { PK_MSG_SENSOR = _IO_MAX + 1 };   /* message types must be above _IO_MAX */

typedef struct {
    uint16_t type;                      /* PK_MSG_SENSOR */
    uint16_t reserved;
    uint32_t seq;
    int32_t pressure_x10;               /* mmHg × 10 */
} pk_sensor_msg_t;

typedef struct {
    uint32_t rate_ul_h;                 /* current effective rate, so the sensor's line model sees the real flow */
    uint32_t reserved;
    uint64_t delivered_nl;              /* total delivered, so the model can compress an occluded line */
    uint8_t sim_occlude;                /* demo control: simulate a blocked line */
    uint8_t pad[7];
} pk_sensor_reply_t;

#endif
