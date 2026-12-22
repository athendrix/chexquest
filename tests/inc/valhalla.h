/* Stand-ins for the console's calls (tests/stress.c) */
#ifndef NATIVE_H
#define NATIVE_H
#include <stddef.h>
#include <stdint.h>
int64_t t_size(const char *); int64_t t_read_at(const char *, uint64_t, void *, size_t); int64_t t_read(const char *, void *, size_t);
int t_active(int); int t_command(int, void *, size_t); int t_bool(const char *, int); int64_t t_int(const char *, int64_t);
void t_log(const char *, size_t); void t_publish(int, const void *, size_t);
#define VH_EXPORT(n)
#define vh_asset_size t_size
#define vh_asset_read_at t_read_at
#define vh_asset_read t_read
#define vh_player_active t_active
#define vh_command t_command
#define vh_setting_bool t_bool
#define vh_setting_int t_int
#define vh_log_n t_log
#define vh_view_publish t_publish
#endif
