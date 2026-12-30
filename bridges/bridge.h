#ifndef EVO_BRIDGE_H
#define EVO_BRIDGE_H

#include <signal.h>
#include <stdint.h>

extern volatile sig_atomic_t g_evo_bridge_stop;

int evo_bridge_stop_fd(void);
void evo_bridge_request_stop(void);

int evo_notify_bridge_run(void);
int evo_tray_bridge_run(void);
int evo_idle_bridge_run(uint32_t secs);
int evo_clip_bridge_run(void);
int evo_polkit_bridge_run(void);

#endif
