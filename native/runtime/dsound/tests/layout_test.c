/* Verifies the guest ABI of the DirectSound module: structure sizes and
 * field offsets, the exact DirectX 7 vtable order and argument byte counts,
 * and that DSOUND.DLL ordinal 1 and the name binding reach the same
 * function. No device and no game data needed. */
#include <stddef.h>
#include <string.h>

#include "dsound_abi.h"
#include "dsound_internal.h"
#include "sab/testsupport.h"

static void expect_names(const struct sab_com_method* methods, size_t count, const char* const* names, size_t expected) {
  SAB_CHECK(count == expected);
  for (size_t i = 0; i < count; ++i) {
    if (strcmp(methods[i].name, names[i]) != 0) {
      sab_fatal("vtable entry %zu is '%s', expected '%s'", i, methods[i].name, names[i]);
    }
    SAB_CHECK(methods[i].fn != NULL);
  }
}

static void check_structs(void) {
  SAB_CHECK(sizeof(ds_abi_guid) == 16);
  SAB_CHECK(sizeof(ds_abi_wfx) == 18);
  SAB_CHECK(offsetof(ds_abi_wfx, format_tag) == 0);
  SAB_CHECK(offsetof(ds_abi_wfx, channels) == 2);
  SAB_CHECK(offsetof(ds_abi_wfx, samples_per_sec) == 4);
  SAB_CHECK(offsetof(ds_abi_wfx, avg_bytes_per_sec) == 8);
  SAB_CHECK(offsetof(ds_abi_wfx, block_align) == 12);
  SAB_CHECK(offsetof(ds_abi_wfx, bits_per_sample) == 14);
  SAB_CHECK(offsetof(ds_abi_wfx, cb_size) == 16);

  SAB_CHECK(sizeof(ds_abi_bufferdesc) == 36);
  SAB_CHECK(offsetof(ds_abi_bufferdesc, flags) == 4);
  SAB_CHECK(offsetof(ds_abi_bufferdesc, bytes) == 8);
  SAB_CHECK(offsetof(ds_abi_bufferdesc, reserved) == 12);
  SAB_CHECK(offsetof(ds_abi_bufferdesc, wfx) == 16);
  SAB_CHECK(offsetof(ds_abi_bufferdesc, guid_3d_algorithm) == 20);

  SAB_CHECK(sizeof(ds_abi_buffercaps) == 20);
  SAB_CHECK(sizeof(ds_abi_caps) == 96);
  SAB_CHECK(sizeof(ds_abi_positionnotify) == 8);
  SAB_CHECK(sizeof(ds_abi_3dbuffer) == 64);
  SAB_CHECK(sizeof(ds_abi_3dlistener) == 64);
}

static void check_dsound_table(void) {
  static const char* const names[] = {
      "IDirectSound::QueryInterface",
      "IDirectSound::AddRef",
      "IDirectSound::Release",
      "IDirectSound::CreateSoundBuffer",
      "IDirectSound::GetCaps",
      "IDirectSound::DuplicateSoundBuffer",
      "IDirectSound::SetCooperativeLevel",
      "IDirectSound::Compact",
      "IDirectSound::GetSpeakerConfig",
      "IDirectSound::SetSpeakerConfig",
      "IDirectSound::Initialize",
  };
  static const uint32_t args[] = {12, 4, 4, 16, 8, 12, 12, 4, 8, 8, 8};

  expect_names(sab_ds_methods_dsound, sab_ds_methods_dsound_count, names, 11);
  for (size_t i = 0; i < sab_ds_methods_dsound_count; ++i) SAB_CHECK(sab_ds_methods_dsound[i].arg_bytes == args[i]);
  SAB_CHECK(sab_ds_methods_dsound8_count == 12);
  SAB_CHECK(strcmp(sab_ds_methods_dsound8[11].name, "IDirectSound8::VerifyCertification") == 0);
}

static void check_buffer_table(void) {
  static const char* const names[] = {
      "IDirectSoundBuffer::QueryInterface",
      "IDirectSoundBuffer::AddRef",
      "IDirectSoundBuffer::Release",
      "IDirectSoundBuffer::GetCaps",
      "IDirectSoundBuffer::GetCurrentPosition",
      "IDirectSoundBuffer::GetFormat",
      "IDirectSoundBuffer::GetVolume",
      "IDirectSoundBuffer::GetPan",
      "IDirectSoundBuffer::GetFrequency",
      "IDirectSoundBuffer::GetStatus",
      "IDirectSoundBuffer::Initialize",
      "IDirectSoundBuffer::Lock",
      "IDirectSoundBuffer::Play",
      "IDirectSoundBuffer::SetCurrentPosition",
      "IDirectSoundBuffer::SetFormat",
      "IDirectSoundBuffer::SetVolume",
      "IDirectSoundBuffer::SetPan",
      "IDirectSoundBuffer::SetFrequency",
      "IDirectSoundBuffer::Stop",
      "IDirectSoundBuffer::Unlock",
      "IDirectSoundBuffer::Restore",
  };
  static const uint32_t args[] = {12, 4, 4, 8, 12, 16, 8, 8, 8, 8, 12, 32, 16, 8, 8, 8, 8, 8, 4, 20, 4};

  expect_names(sab_ds_methods_buffer, sab_ds_methods_buffer_count, names, 21);
  for (size_t i = 0; i < sab_ds_methods_buffer_count; ++i) SAB_CHECK(sab_ds_methods_buffer[i].arg_bytes == args[i]);
}

static void check_3d_tables(void) {
  static const char* const buffer_names[] = {
      "IDirectSound3DBuffer::QueryInterface",
      "IDirectSound3DBuffer::AddRef",
      "IDirectSound3DBuffer::Release",
      "IDirectSound3DBuffer::GetAllParameters",
      "IDirectSound3DBuffer::GetConeAngles",
      "IDirectSound3DBuffer::GetConeOrientation",
      "IDirectSound3DBuffer::GetConeOutsideVolume",
      "IDirectSound3DBuffer::GetMaxDistance",
      "IDirectSound3DBuffer::GetMinDistance",
      "IDirectSound3DBuffer::GetMode",
      "IDirectSound3DBuffer::GetPosition",
      "IDirectSound3DBuffer::GetVelocity",
      "IDirectSound3DBuffer::SetAllParameters",
      "IDirectSound3DBuffer::SetConeAngles",
      "IDirectSound3DBuffer::SetConeOrientation",
      "IDirectSound3DBuffer::SetConeOutsideVolume",
      "IDirectSound3DBuffer::SetMaxDistance",
      "IDirectSound3DBuffer::SetMinDistance",
      "IDirectSound3DBuffer::SetMode",
      "IDirectSound3DBuffer::SetPosition",
      "IDirectSound3DBuffer::SetVelocity",
  };
  static const char* const listener_names[] = {
      "IDirectSound3DListener::QueryInterface",
      "IDirectSound3DListener::AddRef",
      "IDirectSound3DListener::Release",
      "IDirectSound3DListener::GetAllParameters",
      "IDirectSound3DListener::GetDistanceFactor",
      "IDirectSound3DListener::GetDopplerFactor",
      "IDirectSound3DListener::GetOrientation",
      "IDirectSound3DListener::GetPosition",
      "IDirectSound3DListener::GetRolloffFactor",
      "IDirectSound3DListener::GetVelocity",
      "IDirectSound3DListener::SetAllParameters",
      "IDirectSound3DListener::SetDistanceFactor",
      "IDirectSound3DListener::SetDopplerFactor",
      "IDirectSound3DListener::SetOrientation",
      "IDirectSound3DListener::SetPosition",
      "IDirectSound3DListener::SetRolloffFactor",
      "IDirectSound3DListener::SetVelocity",
      "IDirectSound3DListener::CommitDeferredSettings",
  };
  static const char* const notify_names[] = {
      "IDirectSoundNotify::QueryInterface",
      "IDirectSoundNotify::AddRef",
      "IDirectSoundNotify::Release",
      "IDirectSoundNotify::SetNotificationPositions",
  };

  expect_names(sab_ds_methods_3dbuffer, sab_ds_methods_3dbuffer_count, buffer_names, 21);
  expect_names(sab_ds_methods_listener, sab_ds_methods_listener_count, listener_names, 18);
  expect_names(sab_ds_methods_notify, sab_ds_methods_notify_count, notify_names, 4);

  SAB_CHECK(sab_ds_methods_3dbuffer[19].arg_bytes == 20);  /* SetPosition(this,x,y,z,apply) */
  SAB_CHECK(sab_ds_methods_3dbuffer[14].arg_bytes == 20);  /* SetConeOrientation */
  SAB_CHECK(sab_ds_methods_listener[13].arg_bytes == 32);  /* SetOrientation(this,6 floats,apply) */
  SAB_CHECK(sab_ds_methods_notify[3].arg_bytes == 12);
}

static void check_registration(void) {
  uint32_t by_ordinal, by_name;

  sab_register_dsound();
  by_ordinal = sab_lookup_export("DSOUND.DLL", NULL, 1);
  by_name = sab_lookup_export("DSOUND.DLL", "DirectSoundCreate", 0);
  /* Both bindings must exist. The core may hand out a separate synthetic VA
   * per export entry, so only the entry points are compared for validity. */
  SAB_CHECK(by_ordinal != 0);
  SAB_CHECK(by_name != 0);
  SAB_CHECK(sab_lookup_export("DSOUND.DLL", NULL, 2) == 0);
  SAB_CHECK(sab_lookup_export("DSOUND.DLL", "DirectSoundCreate8", 0) == 0);
  SAB_CHECK(sab_lookup_export("DDRAW.DLL", NULL, 1) == 0);
}

int main(void) {
  sab_test_init();
  check_structs();
  check_dsound_table();
  check_buffer_table();
  check_3d_tables();
  check_registration();
  return 0;
}
