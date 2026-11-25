#include "sab/guest.h"

#include "d3d_objects.h"

/* ddraw asks for this export from IDirectDraw7::QueryInterface(IID_IDirect3D7):
 *   HRESULT CreateDirect3D7(IDirectDraw7 *ddraw, IDirect3D7 **out);
 * ARG(0) is the ddraw object's guest VA, ARG(1) the guest out pointer. */
static void create_direct3d7_bridge(void) {
  uint32_t ddraw_va = ARG(0);
  uint32_t out_va = ARG(1);
  if (!out_va) {
    g_eax = 0x80070057u; /* E_INVALIDARG */
    return;
  }
  uint32_t object = d3d7_create(ddraw_va);
  if (!object) {
    g_eax = 0x8007000Eu; /* E_OUTOFMEMORY */
    return;
  }
  sab_wr32(out_va, object);
  g_eax = 0; /* S_OK */
}

static const struct sab_export g_d3d_exports[] = {
    {"SAB_D3D", "CreateDirect3D7", 0, create_direct3d7_bridge, 8},
};

void sab_register_d3d(void) {
  static int registered;
  if (registered) return;
  registered = 1;
  sab_register_exports(g_d3d_exports,
                       sizeof(g_d3d_exports) / sizeof(g_d3d_exports[0]));
}
