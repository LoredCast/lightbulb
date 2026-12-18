#ifndef LB_SENSOR_H
#define LB_SENSOR_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int mode;
    uint32_t width, height, bin, crop_w, crop_h;
} lb_sensor_t;

lb_sensor_t kern_sensor_live(void);
bool kern_sensor_open_gate(lb_sensor_t s);
void kern_sensor_hint(lb_sensor_t s, char *out, size_t cap);
const char *kern_sensor_config_error(uint8_t tap, uint8_t mode, uint8_t codec, uint8_t crop, bool ssd);
size_t kern_sensor_report(char *buf, size_t cap);
size_t kern_sensor_drive_state(char *buf, size_t cap);
bool kern_sensor_trace_active(void);
void kern_sensor_trace_tick(void);
int kern_sensor_trace_toggle(char *detail, size_t cap);
bool kern_memsurvey_active(void);
int kern_memsurvey_toggle(char *detail, size_t cap);
void kern_request_marker_exit(void);

#endif
