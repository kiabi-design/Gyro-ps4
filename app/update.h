#pragma once
enum { UP_IDLE, UP_CHECKING, UP_LATEST, UP_AVAILABLE, UP_DOWNLOADING, UP_INSTALLING, UP_SAVED, UP_FAILED };
extern volatile int up_state, up_percent, up_error, up_step;
extern int up_ssl; /* TLS verify flags of the last failure */
extern char up_version[32];
void up_cleanup(void);      /* removes the temporary package */
void up_check(void);        /* runs in the background */
void up_install(int user);  /* download + install, only after UP_AVAILABLE */
