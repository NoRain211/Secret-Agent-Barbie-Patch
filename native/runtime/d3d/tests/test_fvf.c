#include "d3d_fvf.h"
#include "sab/testsupport.h"

static void check_layout(uint32_t fvf, uint32_t expected_stride,
                         enum d3d_position_kind expected_pos,
                         uint32_t expected_tex_count) {
  struct d3d_fvf_layout l;
  SAB_CHECK(d3d_fvf_decode(fvf, &l));
  SAB_CHECK(l.fvf == fvf);
  if (l.stride != expected_stride)
    sab_log("test_fvf: fvf 0x%x stride %u expected %u", fvf, l.stride,
            expected_stride);
  SAB_CHECK(l.stride == expected_stride);
  SAB_CHECK(l.position == expected_pos);
  SAB_CHECK(l.tex_count == expected_tex_count);
}

static void test_known_formats(void) {
  check_layout(D3DFVF_XYZ, 12, D3D_POSITION_XYZ, 0);
  check_layout(D3DFVF_XYZRHW, 16, D3D_POSITION_XYZRHW, 0);
  check_layout(D3DFVF_VERTEX, 32, D3D_POSITION_XYZ, 1);
  check_layout(D3DFVF_LVERTEX, 28, D3D_POSITION_XYZ, 1);
  check_layout(D3DFVF_TLVERTEX, 32, D3D_POSITION_XYZRHW, 1);
  check_layout(D3DFVF_XYZ | D3DFVF_DIFFUSE, 16, D3D_POSITION_XYZ, 0);
  check_layout(D3DFVF_XYZB5 | D3DFVF_NORMAL | D3DFVF_TEX8 |
                   D3DFVF_DIFFUSE | D3DFVF_SPECULAR,
               12 + 20 + 12 + 4 + 4 + 8 * 8, D3D_POSITION_XYZB, 8);

  struct d3d_fvf_layout l;
  SAB_CHECK(d3d_fvf_decode(D3DFVF_XYZB5, &l));
  SAB_CHECK(l.blend_weights == 5);
  SAB_CHECK(l.blend_offset == 12);
  SAB_CHECK(l.has_normal == false);

  SAB_CHECK(d3d_fvf_decode(D3DFVF_XYZB1 | D3DFVF_NORMAL | D3DFVF_TEX1, &l));
  SAB_CHECK(l.blend_weights == 1);
  SAB_CHECK(l.normal_offset == 16);
  SAB_CHECK(l.tex_offset[0] == 28);
  SAB_CHECK(l.tex_size[0] == 2);
  SAB_CHECK(l.stride == 36);

  SAB_CHECK(d3d_fvf_decode(D3DFVF_XYZ | D3DFVF_TEX2 |
                               D3DFVF_TEXCOORDSIZE1(0) |
                               D3DFVF_TEXCOORDSIZE3(1),
                           &l));
  SAB_CHECK(l.tex_count == 2);
  SAB_CHECK(l.tex_size[0] == 1);
  SAB_CHECK(l.tex_size[1] == 3);
  SAB_CHECK(l.stride == 12 + 4 + 12);

  SAB_CHECK(d3d_fvf_decode(0x112u, &l)); /* XYZ | NORMAL | TEX1 */
  SAB_CHECK(l.position_offset == 0);
  SAB_CHECK(l.normal_offset == 12);
  SAB_CHECK(l.tex_offset[0] == 24);
}

static void test_all_positions(void) {
  const uint32_t masks[] = {D3DFVF_XYZ,     D3DFVF_XYZRHW, D3DFVF_XYZB1,
                            D3DFVF_XYZB2,  D3DFVF_XYZB3,  D3DFVF_XYZB4,
                            D3DFVF_XYZB5};
  const uint32_t base[] = {12, 16, 16, 20, 24, 28, 32};
  const enum d3d_position_kind kinds[] = {
      D3D_POSITION_XYZ, D3D_POSITION_XYZRHW, D3D_POSITION_XYZB,
      D3D_POSITION_XYZB, D3D_POSITION_XYZB, D3D_POSITION_XYZB,
      D3D_POSITION_XYZB};
  for (size_t p = 0; p < sizeof(masks) / sizeof(masks[0]); ++p) {
    for (uint32_t extra = 0; extra < 32; ++extra) {
      for (uint32_t tex_count = 0; tex_count <= 8; ++tex_count) {
        uint32_t fvf = masks[p];
        if (extra & 1) fvf |= D3DFVF_NORMAL;
        if (extra & 2) fvf |= D3DFVF_DIFFUSE;
        if (extra & 4) fvf |= D3DFVF_SPECULAR;
        fvf |= tex_count << D3DFVF_TEXCOUNT_SHIFT;
        uint32_t sizes[8] = {0};
        for (uint32_t t = 0; t < tex_count; ++t) {
          uint32_t code = (extra + t) & 3u;
          sizes[t] = code == 3 ? 1 : code == 0 ? 2 : code == 1 ? 3 : 4;
          fvf |= code << (16 + t * 2);
        }
        struct d3d_fvf_layout l;
        bool ok = d3d_fvf_decode(fvf, &l);
        if (masks[p] == D3DFVF_XYZRHW) {
          /* XYZRHW cannot carry a normal. */
          if (extra & 1) {
            SAB_CHECK(!ok);
            continue;
          }
        }
        SAB_CHECK(ok);
        uint32_t expected = base[p];
        if (extra & 1) expected += 12;
        if (extra & 2) expected += 4;
        if (extra & 4) expected += 4;
        for (uint32_t t = 0; t < tex_count; ++t) expected += sizes[t] * 4;
        SAB_CHECK(l.stride == expected);
        SAB_CHECK(l.position == kinds[p]);
        SAB_CHECK(l.has_normal == ((extra & 1) != 0));
        SAB_CHECK(l.has_diffuse == ((extra & 2) != 0));
        SAB_CHECK(l.has_specular == ((extra & 4) != 0));
        uint32_t offset = base[p];
        if (extra & 1) {
          SAB_CHECK(l.normal_offset == offset);
          offset += 12;
        }
        if (extra & 2) {
          SAB_CHECK(l.diffuse_offset == offset);
          offset += 4;
        }
        if (extra & 4) {
          SAB_CHECK(l.specular_offset == offset);
          offset += 4;
        }
        for (uint32_t t = 0; t < tex_count; ++t) {
          SAB_CHECK(l.tex_offset[t] == offset);
          SAB_CHECK(l.tex_size[t] == sizes[t]);
          offset += sizes[t] * 4;
        }
      }
    }
  }
}

static void test_invalid(void) {
  struct d3d_fvf_layout l;
  SAB_CHECK(!d3d_fvf_decode(0, &l));
  SAB_CHECK(!d3d_fvf_decode(D3DFVF_XYZ | D3DFVF_RESERVED0, &l));
  SAB_CHECK(!d3d_fvf_decode(D3DFVF_XYZ | D3DFVF_RESERVED2, &l));
  SAB_CHECK(!d3d_fvf_decode(D3DFVF_XYZRHW | D3DFVF_NORMAL, &l));
  SAB_CHECK(!d3d_fvf_decode(D3DFVF_XYZ | (9u << D3DFVF_TEXCOUNT_SHIFT), &l));
  SAB_CHECK(!d3d_fvf_decode(0x005u, &l)); /* undefined position mask */
}

int main(void) {
  sab_test_init();
  test_known_formats();
  test_all_positions();
  test_invalid();
  return 0;
}
