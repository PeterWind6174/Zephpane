#pragma once
#include <cstddef>
#include <cstdint>
extern "C" {
struct Session;
struct Signal;
Session *zp_session();
void zp_session_free(Session *);
uint64_t zp_reset(Session *, bool);
uint64_t zp_bind(Session *, uint64_t id, uint64_t geometry);
bool zp_reposition(Session *, uint64_t epoch, uint64_t id, uint64_t track,
                   uint64_t geometry);
void zp_remove(Session *, uint64_t id);
bool zp_accept(Session *, uint64_t epoch, uint64_t id, uint64_t geometry,
               uint64_t track, uint64_t op);
Signal *zp_signal_new(bool host, const char *address);
void zp_signal_free(Signal *);
bool zp_signal_send(const Signal *, const uint8_t *, size_t);
int zp_signal_poll(const Signal *, uint8_t *, size_t);
}
