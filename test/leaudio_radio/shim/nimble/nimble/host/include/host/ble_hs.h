// Host stand-in for NimBLE's ble_hs.h: the few types and codes src/leaudio/app.h, ascs.cpp and vcs.cpp use.
#pragma once
#include <stdint.h>
#include <string.h>
typedef struct {
  uint8_t type;
  uint8_t val[6];
} ble_addr_t;
static inline int ble_addr_cmp(const ble_addr_t *a, const ble_addr_t *b) {
  return a->type != b->type ? (int)a->type - (int)b->type : memcmp(a->val, b->val, 6);
}
enum { BLE_UUID_TYPE_16 = 16, BLE_UUID_TYPE_32 = 32, BLE_UUID_TYPE_128 = 128 };
typedef struct {
  uint8_t type;
} ble_uuid_t;
typedef struct {
  ble_uuid_t u;
  uint16_t value;
} ble_uuid16_t;
typedef struct {
  ble_uuid_t u;
  uint8_t value[16];
} ble_uuid128_t;
typedef union {
  ble_uuid_t u;
  ble_uuid16_t u16;
  ble_uuid128_t u128;
} ble_uuid_any_t;
enum {
  BLE_HS_EALREADY = 2,
  BLE_HS_ENOENT = 5,
  BLE_HS_ENOTCONN = 7,
  BLE_HS_EBADDATA = 10,
  BLE_HS_ETIMEOUT = 13,
  BLE_HS_ERR_ATT_BASE = 0x100,
  BLE_HS_ERR_HCI_BASE = 0x200,
  BLE_HS_ERR_SM_US_BASE = 0x400,
  BLE_HS_ERR_SM_PEER_BASE = 0x500,
};
enum { BLE_ADDR_PUBLIC = 0, BLE_ADDR_RANDOM = 1 };
