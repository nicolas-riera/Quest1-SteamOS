// Quest1-SteamOS shim (constellation/NOTICE.md): the tracker's own logging is compiled out
#pragma once
enum u_logging_level
{
	U_LOGGING_TRACE,
	U_LOGGING_DEBUG,
	U_LOGGING_INFO,
	U_LOGGING_WARN,
	U_LOGGING_ERROR,
};
static inline enum u_logging_level
u_log_get_global_level(void)
{
	return U_LOGGING_WARN;
}
#define U_LOG_T(...) ((void)0)
#define U_LOG_D(...) ((void)0)
#define U_LOG_I(...) ((void)0)
#define U_LOG_W(...) ((void)0)
#define U_LOG_E(...) ((void)0)
