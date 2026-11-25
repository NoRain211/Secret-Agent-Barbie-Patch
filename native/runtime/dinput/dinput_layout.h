/* 32-bit guest layouts for the DirectInput 7 structures this module reads or
 * writes. These mirror the MSVC 6 / DirectX 7 SDK declarations: no host
 * pointers, 4-byte packing, and sizes checked at compile time. Guest code
 * passes its own structs by VA; host code converts with SAB_G2H/SAB_PTR.
 */
#ifndef SAB_DINPUT_LAYOUT_H
#define SAB_DINPUT_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

/* Windows GUID: Data1, Data2, Data3, Data4[8]. */
typedef struct sab_guid {
  uint32_t data1;
  uint16_t data2;
  uint16_t data3;
  uint8_t data4[8];
} sab_guid;

_Static_assert(sizeof(sab_guid) == 16, "GUID is 16 bytes");
_Static_assert(offsetof(sab_guid, data4) == 8, "GUID Data4 offset");

/* DIDATAFORMAT */
typedef struct sab_didat_format {
  uint32_t dwSize;
  uint32_t dwObjSize;
  uint32_t dwFlags;
  uint32_t dwDataSize;
  uint32_t dwNumObjs;
  uint32_t rgodf; /* guest VA of DIOBJECTDATAFORMAT[] */
} sab_didat_format;

_Static_assert(sizeof(sab_didat_format) == 24, "DIDATAFORMAT is 24 bytes");

/* DIOBJECTDATAFORMAT */
typedef struct sab_diobject_dataformat {
  uint32_t pguid; /* guest VA of GUID, or 0 */
  uint32_t dwOfs;
  uint32_t dwType;
  uint32_t dwFlags;
} sab_diobject_dataformat;

_Static_assert(sizeof(sab_diobject_dataformat) == 16, "DIOBJECTDATAFORMAT is 16 bytes");

/* DIDEVICEINSTANCEA (DirectX 5+ layout, dxVersion = 0x0700). */
typedef struct sab_dideviceinstancea {
  uint32_t dwSize;
  sab_guid guidInstance;
  sab_guid guidProduct;
  uint32_t dwDevType;
  char tszInstanceName[260];
  char tszProductName[260];
  sab_guid guidFFDriver;
  uint16_t wUsagePage;
  uint16_t wUsage;
} sab_dideviceinstancea;

_Static_assert(sizeof(sab_dideviceinstancea) == 580, "DIDEVICEINSTANCEA is 0x244 bytes");
_Static_assert(offsetof(sab_dideviceinstancea, guidInstance) == 4, "instance GUID offset");
_Static_assert(offsetof(sab_dideviceinstancea, guidProduct) == 20, "product GUID offset");
_Static_assert(offsetof(sab_dideviceinstancea, dwDevType) == 36, "dev type offset");
_Static_assert(offsetof(sab_dideviceinstancea, tszInstanceName) == 40, "instance name offset");
_Static_assert(offsetof(sab_dideviceinstancea, tszProductName) == 300, "product name offset");
_Static_assert(offsetof(sab_dideviceinstancea, guidFFDriver) == 560, "ff driver offset");

/* DIDEVICEOBJECTINSTANCEA (DirectX 5+ layout). */
typedef struct sab_dideviceobjectinstancea {
  uint32_t dwSize;
  sab_guid guidType;
  uint32_t dwOfs;
  uint32_t dwType;
  uint32_t dwFlags;
  char tszName[260];
  uint32_t dwFFMaxForce;
  uint32_t dwFFForceResolution;
  uint16_t wCollectionNumber;
  uint16_t wDesignatorIndex;
  uint16_t wUsagePage;
  uint16_t wUsage;
  uint32_t dwDimension;
  uint16_t wExponent;
  uint16_t wReportId;
} sab_dideviceobjectinstancea;

_Static_assert(sizeof(sab_dideviceobjectinstancea) == 316,
               "DIDEVICEOBJECTINSTANCEA is 0x13c bytes");
_Static_assert(offsetof(sab_dideviceobjectinstancea, tszName) == 32, "object name offset");

/* DIDEVICEOBJECTDATA (DirectX 7 has no uAppData member). */
typedef struct sab_dideviceobjectdata {
  uint32_t dwOfs;
  uint32_t dwData;
  uint32_t dwTimeStamp;
  uint32_t dwSequence;
} sab_dideviceobjectdata;

_Static_assert(sizeof(sab_dideviceobjectdata) == 16, "DIDEVICEOBJECTDATA is 16 bytes");

/* DIDEVCAPS (DirectX 5+ layout). */
typedef struct sab_didevcaps {
  uint32_t dwSize;
  uint32_t dwFlags;
  uint32_t dwDevType;
  uint32_t dwAxes;
  uint32_t dwButtons;
  uint32_t dwPOVs;
  uint32_t dwFFSamplePeriod;
  uint32_t dwFFMinTimeResolution;
  uint32_t dwFirmwareRevision;
  uint32_t dwHardwareRevision;
  uint32_t dwFFDriverVersion;
} sab_didevcaps;

_Static_assert(sizeof(sab_didevcaps) == 44, "DIDEVCAPS is 44 bytes");

/* DIPROPHEADER and the two property payloads the game uses. */
typedef struct sab_dipropheader {
  uint32_t dwSize;
  uint32_t dwHeaderSize;
  uint32_t dwObj;
  uint32_t dwHow;
} sab_dipropheader;

typedef struct sab_diproprange {
  sab_dipropheader diph;
  int32_t lMin;
  int32_t lMax;
} sab_diproprange;

typedef struct sab_dipropdword {
  sab_dipropheader diph;
  uint32_t dwData;
} sab_dipropdword;

_Static_assert(sizeof(sab_dipropheader) == 16, "DIPROPHEADER is 16 bytes");
_Static_assert(sizeof(sab_diproprange) == 24, "DIPROPRANGE is 24 bytes");
_Static_assert(sizeof(sab_dipropdword) == 20, "DIPROPDWORD is 20 bytes");

/* DIMOUSESTATE / DIMOUSESTATE2 (the game links c_dfDIMouse, 16 bytes). */
typedef struct sab_dimousestate {
  int32_t lX;
  int32_t lY;
  int32_t lZ;
  uint8_t rgbButtons[4];
} sab_dimousestate;

typedef struct sab_dimousestate2 {
  int32_t lX;
  int32_t lY;
  int32_t lZ;
  uint8_t rgbButtons[8];
} sab_dimousestate2;

_Static_assert(sizeof(sab_dimousestate) == 16, "DIMOUSESTATE is 16 bytes");
_Static_assert(sizeof(sab_dimousestate2) == 20, "DIMOUSESTATE2 is 20 bytes");

/* DIJOYSTATE (the game links c_dfDIJoystick, 80 bytes). */
typedef struct sab_dijoystate {
  int32_t lX;
  int32_t lY;
  int32_t lZ;
  int32_t lRx;
  int32_t lRy;
  int32_t lRz;
  int32_t rglSlider[2];
  uint32_t rgdwPOV[4];
  uint8_t rgbButtons[32];
} sab_dijoystate;

_Static_assert(sizeof(sab_dijoystate) == 80, "DIJOYSTATE is 80 bytes");
_Static_assert(offsetof(sab_dijoystate, rgdwPOV) == 32, "DIJOYSTATE POV offset");
_Static_assert(offsetof(sab_dijoystate, rgbButtons) == 48, "DIJOYSTATE buttons offset");

#endif
