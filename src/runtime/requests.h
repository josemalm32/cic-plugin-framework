#ifndef CICFW_REQUESTS_H
#define CICFW_REQUESTS_H
/* Dedicated queue mutex: no HMI or runtime lock on producer thread. */
void cf_requests_start(void);
void cf_requests_stop(void);
void cf_request_leave(int slot);
unsigned cf_requests_take(void);
/* A module worker asks for a call on the HMI thread (CF_MOD_EV_TURN). */
void cf_request_turn(int slot);
unsigned cf_turns_take(void);
int cf_requests_active(void);
#endif
