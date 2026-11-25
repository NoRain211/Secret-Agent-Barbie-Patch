/* GLSL 330 generation for the Direct3D 7 fixed-function pipeline.
 *
 * Generation is pure: the key captures every render/texture-stage state that
 * changes the generated program, and d3d_shader_generate() only produces
 * text.  The GL backend hashes the key and caches linked programs.
 */
#ifndef SAB_D3D_SHADER_H
#define SAB_D3D_SHADER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "d3d_fvf.h"
#include "d3d_state.h"

struct d3d_shader_stage {
  uint32_t color_op;
  uint32_t color_arg1;
  uint32_t color_arg2;
  uint32_t alpha_op;
  uint32_t alpha_arg1;
  uint32_t alpha_arg2;
  uint32_t texcoord_index; /* D3DTSS_TCI_* | set */
  uint32_t transform_flags; /* D3DTTFF_* */
};

struct d3d_shader_key {
  uint32_t fvf;
  uint8_t position; /* enum d3d_position_kind */
  uint8_t blend_weights;
  uint8_t has_normal;
  uint8_t has_diffuse;
  uint8_t has_specular;
  uint8_t tex_count;
  uint8_t tex_size[D3DMAX_TEXCOORDS];
  uint8_t stage_count;
  struct d3d_shader_stage stage[D3DMAX_TEXTURE_STAGES];
  uint8_t lighting;
  uint8_t color_vertex;
  uint8_t specular_enable;
  uint8_t local_viewer;
  uint8_t normalize_normals;
  uint8_t flat_shade;
  uint8_t alpha_test;
  uint8_t alpha_func;
  uint8_t fog_vertex_mode;
  uint8_t fog_table_mode;
  uint8_t range_fog;
  uint8_t vertex_blend; /* D3DVBF_* */
  uint8_t clip_plane_mask;
  uint8_t diffuse_src;
  uint8_t ambient_src;
  uint8_t specular_src;
  uint8_t emissive_src;
  uint8_t color_key;
  uint8_t light_enabled[D3DMAX_LIGHTS];
  uint8_t light_type[D3DMAX_LIGHTS];
};

void d3d_shader_key_from_state(const struct d3d_device_state* state,
                               const struct d3d_fvf_layout* fvf,
                               struct d3d_shader_key* out);
uint64_t d3d_shader_key_hash(const struct d3d_shader_key* key);

/* Allocates two NUL-terminated GLSL sources.  Returns false on allocation
 * failure.  The caller frees them with free(). */
bool d3d_shader_generate(const struct d3d_shader_key* key, char** vertex_src,
                         char** fragment_src);

/* Names shared with d3d_gl.c. */
#define D3D_SHADER_U_PROJ "u_proj"
#define D3D_SHADER_U_WORLD "u_world"
#define D3D_SHADER_U_VIEW "u_view"
#define D3D_SHADER_U_NORMAL_CAM "u_normal_cam"
#define D3D_SHADER_U_VIEWPORT "u_vp"
#define D3D_SHADER_U_ZRANGE "u_zrange"
#define D3D_SHADER_U_TEXMAT "u_texmat"
#define D3D_SHADER_U_LIGHT_POS "u_light_pos"
#define D3D_SHADER_U_LIGHT_DIR "u_light_dir"
#define D3D_SHADER_U_LIGHT_DIFFUSE "u_light_diffuse"
#define D3D_SHADER_U_LIGHT_SPECULAR "u_light_specular"
#define D3D_SHADER_U_LIGHT_AMBIENT "u_light_ambient"
#define D3D_SHADER_U_LIGHT_ATTEN "u_light_atten"
#define D3D_SHADER_U_LIGHT_SPOT "u_light_spot"
#define D3D_SHADER_U_MAT_DIFFUSE "u_material_diffuse"
#define D3D_SHADER_U_MAT_AMBIENT "u_material_ambient"
#define D3D_SHADER_U_MAT_SPECULAR "u_material_specular"
#define D3D_SHADER_U_MAT_EMISSIVE "u_material_emissive"
#define D3D_SHADER_U_MAT_POWER "u_material_power"
#define D3D_SHADER_U_GLOBAL_AMBIENT "u_global_ambient"
#define D3D_SHADER_U_FOG_START "u_fog_start"
#define D3D_SHADER_U_FOG_END "u_fog_end"
#define D3D_SHADER_U_FOG_DENSITY "u_fog_density"
#define D3D_SHADER_U_FOG_COLOR "u_fog_color"
#define D3D_SHADER_U_ALPHA_REF "u_alpha_ref"
#define D3D_SHADER_U_TFACTOR "u_tfactor"
#define D3D_SHADER_U_CLIP_PLANE "u_clip_plane"
#define D3D_SHADER_U_TEX_PREFIX "u_tex"
#define D3D_SHADER_U_COLOR_KEY "u_color_key0"
#define D3D_SHADER_U_KEY_COLOR "u_key_color0"
#define D3D_SHADER_U_KEY_EPSILON "u_key_epsilon"

#endif /* SAB_D3D_SHADER_H */
