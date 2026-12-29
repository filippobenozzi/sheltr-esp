#pragma once
extern void (*g_beforeRestart)();
inline int esp_register_shutdown_handler(void (*handler)()) { g_beforeRestart = handler; return 0; }
