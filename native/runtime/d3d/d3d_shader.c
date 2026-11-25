#include "d3d_shader.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ── Key construction ─────────────────────────────────────────────────── */

void d3d_shader_key_from_state(const struct d3d_device_state* state,
                               const struct d3d_fvf_layout* fvf,
                               struct d3d_shader_key* out) {
  memset(out, 0, sizeof(*out));
  const uint32_t* rs = state->render_state;
  out->fvf = fvf->fvf;
  out->position = (uint8_t)fvf->position;
  out->blend_weights = fvf->blend_weights;
  out->has_normal = fvf->has_normal ? 1 : 0;
  out->has_diffuse = fvf->has_diffuse ? 1 : 0;
  out->has_specular = fvf->has_specular ? 1 : 0;
  out->tex_count = fvf->tex_count;
  for (uint32_t i = 0; i < fvf->tex_count; ++i) out->tex_size[i] = fvf->tex_size[i];

  out->stage_count = (uint8_t)d3d_active_stage_count(state);
  for (uint32_t i = 0; i < out->stage_count; ++i) {
    const uint32_t* t = state->stage[i].state;
    out->stage[i].color_op = t[D3DTSS_COLOROP];
    out->stage[i].color_arg1 = t[D3DTSS_COLORARG1];
    out->stage[i].color_arg2 = t[D3DTSS_COLORARG2];
    out->stage[i].alpha_op = t[D3DTSS_ALPHAOP];
    out->stage[i].alpha_arg1 = t[D3DTSS_ALPHAARG1];
    out->stage[i].alpha_arg2 = t[D3DTSS_ALPHAARG2];
    out->stage[i].texcoord_index = t[D3DTSS_TEXCOORDINDEX];
    out->stage[i].transform_flags = t[D3DTSS_TEXTURETRANSFORMFLAGS];
  }

  out->lighting = rs[D3DRS_LIGHTING] && fvf->has_normal &&
                          fvf->position != D3D_POSITION_XYZRHW
                      ? 1
                      : 0;
  out->color_vertex = rs[D3DRS_COLORVERTEX] ? 1 : 0;
  out->specular_enable = rs[D3DRS_SPECULARENABLE] ? 1 : 0;
  out->local_viewer = rs[D3DRS_LOCALVIEWER] ? 1 : 0;
  out->normalize_normals = rs[D3DRS_NORMALIZENORMALS] ? 1 : 0;
  out->flat_shade = rs[D3DRS_SHADEMODE] == D3DSHADE_FLAT ? 1 : 0;
  out->alpha_test = rs[D3DRS_ALPHATESTENABLE] ? 1 : 0;
  out->alpha_func = (uint8_t)rs[D3DRS_ALPHAFUNC];
  if (rs[D3DRS_FOGENABLE]) {
    out->fog_vertex_mode = (uint8_t)rs[D3DRS_FOGVERTEXMODE];
    out->fog_table_mode = (uint8_t)rs[D3DRS_FOGTABLEMODE];
  } else {
    out->fog_vertex_mode = D3DFOG_NONE;
    out->fog_table_mode = D3DFOG_NONE;
  }
  out->range_fog = rs[D3DRS_RANGEFOGENABLE] ? 1 : 0;
  out->vertex_blend =
      fvf->blend_weights && rs[D3DRS_VERTEXBLEND] != D3DVBF_DISABLE
          ? (uint8_t)rs[D3DRS_VERTEXBLEND]
          : (uint8_t)D3DVBF_DISABLE;
  out->clip_plane_mask = (uint8_t)(rs[D3DRS_CLIPPLANEENABLE] & 0x3Fu);
  out->diffuse_src = (uint8_t)rs[D3DRS_DIFFUSEMATERIALSOURCE];
  out->ambient_src = (uint8_t)rs[D3DRS_AMBIENTMATERIALSOURCE];
  out->specular_src = (uint8_t)rs[D3DRS_SPECULARMATERIALSOURCE];
  out->emissive_src = (uint8_t)rs[D3DRS_EMISSIVEMATERIALSOURCE];
  out->color_key = rs[D3DRS_COLORKEYENABLE] ? 1 : 0;
  for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) {
    out->light_enabled[i] = state->light_enabled[i] ? 1 : 0;
    out->light_type[i] = (uint8_t)state->light[i].type;
  }
  if (!out->lighting) {
    for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) out->light_enabled[i] = 0;
  }
}

uint64_t d3d_shader_key_hash(const struct d3d_shader_key* key) {
  const uint8_t* p = (const uint8_t*)key;
  uint64_t h = 1469598103934665603ull;
  for (size_t i = 0; i < sizeof(*key); ++i) {
    h ^= p[i];
    h *= 1099511628211ull;
  }
  return h;
}

/* ── Text builder ─────────────────────────────────────────────────────── */

struct sb {
  char* data;
  size_t len;
  size_t cap;
  bool failed;
};

static void sb_init(struct sb* b, size_t initial) {
  b->data = (char*)malloc(initial);
  b->len = 0;
  b->cap = b->data ? initial : 0;
  b->failed = b->data == NULL;
  if (b->data) b->data[0] = '\0';
}

static void sb_reserve(struct sb* b, size_t extra) {
  if (b->failed) return;
  if (b->len + extra + 1 <= b->cap) return;
  size_t cap = b->cap ? b->cap : 4096;
  while (cap < b->len + extra + 1) cap *= 2;
  char* p = (char*)realloc(b->data, cap);
  if (!p) {
    b->failed = true;
    return;
  }
  b->data = p;
  b->cap = cap;
}

static void sb_addf(struct sb* b, const char* fmt, ...) {
  if (b->failed) return;
  va_list ap;
  va_start(ap, fmt);
  va_list copy;
  va_copy(copy, ap);
  int need = vsnprintf(NULL, 0, fmt, copy);
  va_end(copy);
  if (need < 0) {
    b->failed = true;
    va_end(ap);
    return;
  }
  sb_reserve(b, (size_t)need);
  if (!b->failed) {
    vsnprintf(b->data + b->len, b->cap - b->len, fmt, ap);
    b->len += (size_t)need;
  }
  va_end(ap);
}

static char* sb_finish(struct sb* b) {
  if (b->failed) {
    free(b->data);
    return NULL;
  }
  return b->data;
}

/* ── Shared emission ──────────────────────────────────────────────────── */

static void emit_attribute_inputs(struct sb* b) {
  sb_addf(b, "layout(location=0) in vec3 a_position;\n");
  sb_addf(b, "layout(location=1) in vec3 a_normal;\n");
  sb_addf(b, "layout(location=2) in vec4 a_diffuse;\n");
  sb_addf(b, "layout(location=3) in vec4 a_specular;\n");
  for (int i = 0; i < (int)D3DMAX_TEXCOORDS; ++i) {
    sb_addf(b, "layout(location=%d) in vec4 a_tex%d;\n", 4 + i, i);
  }
  sb_addf(b, "layout(location=12) in vec4 a_weights;\n");
  sb_addf(b, "layout(location=13) in float a_weight4;\n");
}

static void emit_vertex_uniforms(struct sb* b) {
  sb_addf(b, "uniform mat4 %s;\n", D3D_SHADER_U_PROJ);
  sb_addf(b, "uniform mat4 %s[4];\n", D3D_SHADER_U_WORLD);
  sb_addf(b, "uniform mat4 %s;\n", D3D_SHADER_U_VIEW);
  sb_addf(b, "uniform mat3 %s;\n", D3D_SHADER_U_NORMAL_CAM);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_VIEWPORT);
  sb_addf(b, "uniform vec2 %s;\n", D3D_SHADER_U_ZRANGE);
  for (int i = 0; i < (int)D3DMAX_TEXTURE_STAGES; ++i) {
    sb_addf(b, "uniform mat4 %s%d;\n", D3D_SHADER_U_TEXMAT, i);
  }
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_POS);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_DIR);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_DIFFUSE);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_SPECULAR);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_AMBIENT);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_ATTEN);
  sb_addf(b, "uniform vec4 %s[8];\n", D3D_SHADER_U_LIGHT_SPOT);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_MAT_DIFFUSE);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_MAT_AMBIENT);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_MAT_SPECULAR);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_MAT_EMISSIVE);
  sb_addf(b, "uniform float %s;\n", D3D_SHADER_U_MAT_POWER);
  sb_addf(b, "uniform vec4 %s;\n", D3D_SHADER_U_GLOBAL_AMBIENT);
  sb_addf(b, "uniform float %s;\n", D3D_SHADER_U_FOG_START);
  sb_addf(b, "uniform float %s;\n", D3D_SHADER_U_FOG_END);
  sb_addf(b, "uniform float %s;\n", D3D_SHADER_U_FOG_DENSITY);
  sb_addf(b, "uniform vec4 %s[6];\n", D3D_SHADER_U_CLIP_PLANE);
}

static void emit_varyings(struct sb* b, const struct d3d_shader_key* key,
                          bool fragment) {
  const char* dir = fragment ? "in" : "out";
  sb_addf(b, "%s %s vec4 v_color;\n", key->flat_shade ? "flat" : "",
          dir);
  sb_addf(b, "%s %s vec4 v_specular;\n", key->flat_shade ? "flat" : "",
          dir);
  for (uint32_t i = 0; i < key->stage_count; ++i) {
    sb_addf(b, "%s vec4 v_tex%u;\n", dir, i);
  }
  sb_addf(b, "%s float v_fog;\n", dir);
}

/* Material component source selection for the lighting path. */
static const char* material_source_expr(const struct d3d_shader_key* key,
                                        uint8_t src, const char* material,
                                        bool has_color1, bool has_color2) {
  if (!key->color_vertex) return material;
  switch (src) {
    case D3DMCS_COLOR1:
      return has_color1 ? "a_diffuse.bgra" : material;
    case D3DMCS_COLOR2:
      return has_color2 ? "a_specular.bgra" : material;
    default:
      return material;
  }
}

static void emit_position(struct sb* b, const struct d3d_shader_key* key) {
  if (key->position == D3D_POSITION_XYZRHW) {
    sb_addf(b,
            "  gl_Position = vec4(2.0 * (a_position.x - %s.x) / max(%s.z, 1.0) - 1.0,\n"
            "                     2.0 * (a_position.y - %s.y) / max(%s.w, 1.0) - 1.0,\n"
            "                     2.0 * a_position.z - 1.0,\n"
            "                     1.0);\n",
            D3D_SHADER_U_VIEWPORT, D3D_SHADER_U_VIEWPORT,
            D3D_SHADER_U_VIEWPORT, D3D_SHADER_U_VIEWPORT);
    sb_addf(b, "  vec4 wp = vec4(a_position.xyz, 1.0);\n");
    sb_addf(b, "  vec3 cam = a_position.xyz;\n");
    return;
  }

  sb_addf(b, "  vec4 pos = vec4(a_position, 1.0);\n");
  if (key->position == D3D_POSITION_XYZB &&
      key->vertex_blend != D3DVBF_DISABLE && key->blend_weights > 0) {
    uint32_t explicit_weights = key->blend_weights;
    if (explicit_weights > 3) explicit_weights = 3;
    sb_addf(b, "  vec4 wp = a_weights.x * (%s[0] * pos);\n", D3D_SHADER_U_WORLD);
    if (explicit_weights > 1) {
      sb_addf(b, "  wp += a_weights.y * (%s[1] * pos);\n", D3D_SHADER_U_WORLD);
    }
    if (explicit_weights > 2) {
      sb_addf(b, "  wp += a_weights.z * (%s[2] * pos);\n", D3D_SHADER_U_WORLD);
    }
    sb_addf(b, "  float wremain = 1.0 - (a_weights.x");
    if (explicit_weights > 1) sb_addf(b, " + a_weights.y");
    if (explicit_weights > 2) sb_addf(b, " + a_weights.z");
    sb_addf(b, ");\n");
    sb_addf(b, "  wp += wremain * (%s[%u] * pos);\n", D3D_SHADER_U_WORLD,
            explicit_weights);
  } else {
    sb_addf(b, "  vec4 wp = %s[0] * pos;\n", D3D_SHADER_U_WORLD);
  }
  sb_addf(b, "  vec3 cam = (%s * wp).xyz;\n", D3D_SHADER_U_VIEW);
  sb_addf(b,
          "  vec4 cp = %s * wp;\n"
          "  gl_Position = vec4(cp.x, -cp.y,\n"
          "      cp.z * (2.0 * (%s.y - %s.x)) + cp.w * (2.0 * %s.x - 1.0),\n"
          "      cp.w);\n",
          D3D_SHADER_U_PROJ, D3D_SHADER_U_ZRANGE, D3D_SHADER_U_ZRANGE,
          D3D_SHADER_U_ZRANGE);
}

static void emit_texcoord(struct sb* b, const struct d3d_shader_key* key,
                          uint32_t stage) {
  const struct d3d_shader_stage* st = &key->stage[stage];
  const uint32_t tci = st->texcoord_index & D3DTSS_TCI_MASK;
  const uint32_t source = st->texcoord_index & 0xFFFFu;
  const uint32_t count = st->transform_flags & D3DTTFF_COUNTMASK;
  const bool projected = (st->transform_flags & D3DTTFF_PROJECTED) != 0;

  if (tci == D3DTSS_TCI_CAMERASPACENORMAL ||
      tci == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) {
    sb_addf(b, "  vec3 tgen_n%u = normalize(%s * a_normal);\n", stage,
            D3D_SHADER_U_NORMAL_CAM);
  }
  sb_addf(b, "  vec4 tc%u = vec4(0.0, 0.0, 0.0, 1.0);\n", stage);
  if (tci == D3DTSS_TCI_CAMERASPACENORMAL) {
    sb_addf(b, "  tc%u = vec4(tgen_n%u, 1.0);\n", stage, stage);
  } else if (tci == D3DTSS_TCI_CAMERASPACEPOSITION) {
    sb_addf(b, "  tc%u = vec4(cam, 1.0);\n", stage);
  } else if (tci == D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR) {
    sb_addf(b,
            "  { vec3 tgen_v%u = normalize(-cam);\n"
            "    tc%u = vec4(2.0 * dot(tgen_n%u, tgen_v%u) * tgen_n%u - tgen_v%u, 1.0); }\n",
            stage, stage, stage, stage, stage, stage);
  } else {
    if (source < key->tex_count) {
      sb_addf(b, "  tc%u = a_tex%u;\n", stage, source);
    }
  }

  if (count > 0) {
    sb_addf(b, "  tc%u = %s%u * tc%u;\n", stage, D3D_SHADER_U_TEXMAT, stage,
            stage);
    if (projected) {
      sb_addf(b, "  tc%u.xy /= (abs(tc%u.w) > 1e-6 ? tc%u.w : 1.0);\n", stage,
              stage, stage);
    }
  }
  if (count == 1) sb_addf(b, "  tc%u.y = 0.0;\n", stage);
  sb_addf(b, "  v_tex%u = tc%u;\n", stage, stage);
}

static void emit_lighting(struct sb* b, const struct d3d_shader_key* key) {
  const bool has_diffuse = key->has_diffuse != 0;
  const bool has_specular = key->has_specular != 0;
  const char* diffuse_expr = material_source_expr(
      key, key->diffuse_src, "u_material_diffuse", has_diffuse, has_specular);
  const char* ambient_expr = material_source_expr(
      key, key->ambient_src, "u_material_ambient", has_diffuse, has_specular);
  const char* specular_expr = material_source_expr(
      key, key->specular_src, "u_material_specular", has_diffuse, has_specular);
  const char* emissive_expr = material_source_expr(
      key, key->emissive_src, "u_material_emissive", has_diffuse, has_specular);

  sb_addf(b, "  vec4 mat_diffuse = %s;\n", diffuse_expr);
  sb_addf(b, "  vec4 mat_ambient = %s;\n", ambient_expr);
  sb_addf(b, "  vec4 mat_specular = %s;\n", specular_expr);
  sb_addf(b, "  vec4 mat_emissive = %s;\n", emissive_expr);
  sb_addf(b, "  vec3 N = normalize(%s * a_normal);\n", D3D_SHADER_U_NORMAL_CAM);
  sb_addf(b, "  vec3 V = %s ? normalize(-cam) : vec3(0.0, 0.0, -1.0);\n",
          key->local_viewer ? "true" : "false");
  sb_addf(b, "  vec3 acc_amb = %s.rgb;\n", D3D_SHADER_U_GLOBAL_AMBIENT);
  sb_addf(b, "  vec3 acc_diff = vec3(0.0);\n");
  sb_addf(b, "  vec3 acc_spec = vec3(0.0);\n");

  for (uint32_t i = 0; i < D3DMAX_LIGHTS; ++i) {
    if (!key->light_enabled[i]) continue;
    const uint32_t type = key->light_type[i];
    if (type == D3DLIGHT_DIRECTIONAL) {
      sb_addf(b, "  { vec3 L = normalize(-%s[%u].xyz);\n",
              D3D_SHADER_U_LIGHT_DIR, i);
      sb_addf(b, "    float atten = 1.0; float spot = 1.0;\n");
    } else {
      sb_addf(b, "  { vec3 toL = %s[%u].xyz - cam;\n",
              D3D_SHADER_U_LIGHT_POS, i);
      sb_addf(b, "    float d = length(toL);\n");
      sb_addf(b, "    vec3 L = d > 0.0 ? toL / d : vec3(0.0, 0.0, 1.0);\n");
      sb_addf(b,
              "    float atten = 1.0 / max(%s[%u].x + %s[%u].y * d + %s[%u].z * d * d, 1e-6);\n",
              D3D_SHADER_U_LIGHT_ATTEN, i, D3D_SHADER_U_LIGHT_ATTEN, i,
              D3D_SHADER_U_LIGHT_ATTEN, i);
      sb_addf(b, "    if (%s[%u].w > 0.0 && d > %s[%u].w) atten = 0.0;\n",
              D3D_SHADER_U_LIGHT_ATTEN, i, D3D_SHADER_U_LIGHT_ATTEN, i);
      sb_addf(b, "    float spot = 1.0;\n");
      if (type == D3DLIGHT_SPOT || type == D3DLIGHT_GLSPOT) {
        sb_addf(b,
                "    { float cd = dot(normalize(-%s[%u].xyz), L);\n"
                "      spot = clamp((cd - %s[%u].y) / max(%s[%u].x - %s[%u].y, 1e-6), 0.0, 1.0);\n"
                "      spot = pow(spot, max(%s[%u].z, 1.0)); }\n",
                D3D_SHADER_U_LIGHT_DIR, i, D3D_SHADER_U_LIGHT_SPOT, i,
                D3D_SHADER_U_LIGHT_SPOT, i, D3D_SHADER_U_LIGHT_SPOT, i,
                D3D_SHADER_U_LIGHT_SPOT, i);
      }
    }
    sb_addf(b, "    float ndl = max(dot(N, L), 0.0);\n");
    sb_addf(b, "    acc_diff += %s[%u].rgb * (ndl * atten * spot);\n",
            D3D_SHADER_U_LIGHT_DIFFUSE, i);
    sb_addf(b, "    acc_amb += %s[%u].rgb * (atten * spot);\n",
            D3D_SHADER_U_LIGHT_AMBIENT, i);
    if (key->specular_enable) {
      sb_addf(b,
              "    if (%s > 0.0) { vec3 H = normalize(L + V);\n"
              "      acc_spec += %s[%u].rgb * (pow(max(dot(N, H), 0.0), %s) * atten * spot); }\n",
              D3D_SHADER_U_MAT_POWER, D3D_SHADER_U_LIGHT_SPECULAR, i,
              D3D_SHADER_U_MAT_POWER);
    }
    sb_addf(b, "  }\n");
  }

  sb_addf(b,
          "  vec3 lit = mat_emissive.rgb + mat_ambient.rgb * acc_amb +\n"
          "             mat_diffuse.rgb * acc_diff + mat_specular.rgb * acc_spec;\n");
  sb_addf(b, "  vec4 color = vec4(clamp(lit, 0.0, 1.0), mat_diffuse.a);\n");
  if (key->specular_enable) {
    sb_addf(b, "  vec4 spec_out = vec4(clamp(mat_specular.rgb * acc_spec, 0.0, 1.0), 0.0);\n");
  } else {
    sb_addf(b, "  vec4 spec_out = vec4(0.0);\n");
  }
  sb_addf(b, "  v_color = color;\n");
  sb_addf(b, "  v_specular = spec_out;\n");
}

static void emit_unlit_color(struct sb* b, const struct d3d_shader_key* key) {
  if (key->has_diffuse) {
    sb_addf(b, "  vec4 base = a_diffuse.bgra;\n");
  } else {
    sb_addf(b, "  vec4 base = %s;\n", D3D_SHADER_U_MAT_DIFFUSE);
  }
  sb_addf(b, "  v_color = vec4(base.rgb, base.a);\n");
  if (key->specular_enable && key->has_specular) {
    sb_addf(b, "  v_specular = a_specular.bgra;\n");
  } else {
    sb_addf(b, "  v_specular = vec4(0.0);\n");
  }
}

static void emit_vertex_fog(struct sb* b, const struct d3d_shader_key* key) {
  if (key->fog_vertex_mode == D3DFOG_NONE) {
    sb_addf(b, "  v_fog = 1.0;\n");
    return;
  }
  sb_addf(b, "  float fog_d = %s ? length(cam) : cam.z;\n",
          key->range_fog ? "true" : "false");
  if (key->fog_vertex_mode == D3DFOG_LINEAR) {
    sb_addf(b,
            "  v_fog = clamp((%s - fog_d) / max(%s - %s, 1e-6), 0.0, 1.0);\n",
            D3D_SHADER_U_FOG_END, D3D_SHADER_U_FOG_END,
            D3D_SHADER_U_FOG_START);
  } else if (key->fog_vertex_mode == D3DFOG_EXP) {
    sb_addf(b, "  v_fog = clamp(exp(-%s * fog_d), 0.0, 1.0);\n",
            D3D_SHADER_U_FOG_DENSITY);
  } else {
    sb_addf(b,
            "  v_fog = clamp(exp(-(%s * fog_d) * (%s * fog_d)), 0.0, 1.0);\n",
            D3D_SHADER_U_FOG_DENSITY, D3D_SHADER_U_FOG_DENSITY);
  }
}

static void emit_clip_planes(struct sb* b, const struct d3d_shader_key* key) {
  for (uint32_t i = 0; i < D3DMAXUSERCLIPPLANES; ++i) {
    if (!(key->clip_plane_mask & (1u << i))) continue;
    sb_addf(b, "  gl_ClipDistance[%u] = dot(vec4(wp.xyz, 1.0), %s[%u]);\n", i,
            D3D_SHADER_U_CLIP_PLANE, i);
  }
}

static char* build_vertex_shader(const struct d3d_shader_key* key) {
  struct sb b;
  sb_init(&b, 16384);
  sb_addf(&b, "#version 330 core\n");
  emit_attribute_inputs(&b);
  emit_varyings(&b, key, false);
  emit_vertex_uniforms(&b);
  sb_addf(&b, "\nvoid main() {\n");
  emit_position(&b, key);
  if (key->lighting) {
    emit_lighting(&b, key);
  } else {
    emit_unlit_color(&b, key);
  }
  for (uint32_t i = 0; i < key->stage_count; ++i) emit_texcoord(&b, key, i);
  emit_vertex_fog(&b, key);
  emit_clip_planes(&b, key);
  sb_addf(&b, "}\n");
  return sb_finish(&b);
}

/* ── Fragment shader ──────────────────────────────────────────────────── */

static void emit_arg(struct sb* b, uint32_t arg, uint32_t stage) {
  const uint32_t base = arg & D3DTA_SELECTMASK;
  const bool complement = (arg & D3DTA_COMPLEMENT) != 0;
  const bool replicate = (arg & D3DTA_ALPHAREPLICATE) != 0;
  const char* expr;
  char texbuf[16];
  switch (base) {
    case D3DTA_DIFFUSE: expr = "v_color"; break;
    case D3DTA_TEXTURE:
      snprintf(texbuf, sizeof(texbuf), "t%u", stage);
      expr = texbuf;
      break;
    case D3DTA_TFACTOR: expr = D3D_SHADER_U_TFACTOR; break;
    case D3DTA_SPECULAR: expr = "v_specular"; break;
    case D3DTA_CURRENT:
    default: expr = "current"; break;
  }
  if (!complement && !replicate) {
    sb_addf(b, "%s", expr);
    return;
  }
  sb_addf(b, "(");
  if (complement) sb_addf(b, "(vec4(1.0) - %s)", expr);
  else sb_addf(b, "%s", expr);
  if (replicate) sb_addf(b, ".aaaa");
  sb_addf(b, ")");
}

/* Emit a color expression.  `stage` selects the texture sample variable. */
static void emit_color_op(struct sb* b, const struct d3d_shader_key* key,
                          uint32_t stage) {
  const uint32_t op = key->stage[stage].color_op;
  sb_addf(b, "  vec3 cs = ");
  switch (op) {
    case D3DTOP_SELECTARG1: sb_addf(b, "c1.rgb"); break;
    case D3DTOP_SELECTARG2: sb_addf(b, "c2.rgb"); break;
    case D3DTOP_MODULATE: sb_addf(b, "c1.rgb * c2.rgb"); break;
    case D3DTOP_MODULATE2X: sb_addf(b, "c1.rgb * c2.rgb * 2.0"); break;
    case D3DTOP_MODULATE4X: sb_addf(b, "c1.rgb * c2.rgb * 4.0"); break;
    case D3DTOP_ADD: sb_addf(b, "c1.rgb + c2.rgb"); break;
    case D3DTOP_ADDSIGNED: sb_addf(b, "c1.rgb + c2.rgb - 0.5"); break;
    case D3DTOP_ADDSIGNED2X:
      sb_addf(b, "(c1.rgb + c2.rgb - 0.5) * 2.0");
      break;
    case D3DTOP_SUBTRACT: sb_addf(b, "c1.rgb - c2.rgb"); break;
    case D3DTOP_ADDSMOOTH: sb_addf(b, "c1.rgb + c2.rgb - c1.rgb * c2.rgb"); break;
    case D3DTOP_BLENDDIFFUSEALPHA:
      sb_addf(b, "mix(c2.rgb, c1.rgb, v_color.a)");
      break;
    case D3DTOP_BLENDTEXTUREALPHA:
      sb_addf(b, "mix(c2.rgb, c1.rgb, t%u.a)", stage);
      break;
    case D3DTOP_BLENDFACTORALPHA:
      sb_addf(b, "mix(c2.rgb, c1.rgb, %s.a)", D3D_SHADER_U_TFACTOR);
      break;
    case D3DTOP_BLENDTEXTUREALPHAPM:
      sb_addf(b, "c1.rgb + c2.rgb * (1.0 - t%u.a)", stage);
      break;
    case D3DTOP_BLENDCURRENTALPHA:
      sb_addf(b, "mix(c2.rgb, c1.rgb, current.a)");
      break;
    case D3DTOP_PREMODULATE:
      /* Not supported by all D3D7 adapters; this is the premultiplied-alpha
       * interpretation of the operation. */
      sb_addf(b, "c1.rgb * c1.a + c2.rgb");
      break;
    case D3DTOP_MODULATEALPHA_ADDCOLOR:
      sb_addf(b, "c1.rgb + c2.rgb * c1.a");
      break;
    case D3DTOP_MODULATECOLOR_ADDALPHA:
      sb_addf(b, "c1.rgb * c2.rgb + c1.a");
      break;
    case D3DTOP_MODULATEINVALPHA_ADDCOLOR:
      sb_addf(b, "c1.rgb + c2.rgb * (1.0 - c1.a)");
      break;
    case D3DTOP_MODULATEINVCOLOR_ADDALPHA:
      sb_addf(b, "(vec3(1.0) - c1.rgb) * c2.rgb + c1.a");
      break;
    case D3DTOP_BUMPENVMAP:
    case D3DTOP_BUMPENVMAPLUMINANCE:
      /* Approximate: the bump perturbation needs a dependent texture read
       * that GL 3.3 can do, but the game's stages do not use it. */
      sb_addf(b, "c1.rgb * c2.rgb");
      break;
    case D3DTOP_DOTPRODUCT3:
      sb_addf(b, "vec3(clamp(4.0 * dot(c1.rgb - 0.5, c2.rgb - 0.5), 0.0, 1.0))");
      break;
    default: sb_addf(b, "c1.rgb * c2.rgb"); break;
  }
  sb_addf(b, ";\n");
}

static const char* alpha_compare_op(uint32_t func) {
  switch (func) {
    case D3DCMP_NEVER: return "false";
    case D3DCMP_LESS: return "current.a < %s";
    case D3DCMP_EQUAL: return "current.a == %s";
    case D3DCMP_LESSEQUAL: return "current.a <= %s";
    case D3DCMP_GREATER: return "current.a > %s";
    case D3DCMP_NOTEQUAL: return "current.a != %s";
    case D3DCMP_GREATEREQUAL: return "current.a >= %s";
    default: return NULL;
  }
}

static char* build_fragment_shader(const struct d3d_shader_key* key) {
  struct sb b;
  sb_init(&b, 16384);
  sb_addf(&b, "#version 330 core\n");
  emit_varyings(&b, key, true);
  sb_addf(&b, "uniform vec4 %s;\n", D3D_SHADER_U_TFACTOR);
  sb_addf(&b, "uniform float %s;\n", D3D_SHADER_U_ALPHA_REF);
  sb_addf(&b, "uniform vec3 %s;\n", D3D_SHADER_U_FOG_COLOR);
  sb_addf(&b, "uniform float %s;\n", D3D_SHADER_U_FOG_START);
  sb_addf(&b, "uniform float %s;\n", D3D_SHADER_U_FOG_END);
  sb_addf(&b, "uniform float %s;\n", D3D_SHADER_U_FOG_DENSITY);
  if (key->color_key) {
    sb_addf(&b, "uniform bool %s;\n", D3D_SHADER_U_COLOR_KEY);
    sb_addf(&b, "uniform vec3 %s;\n", D3D_SHADER_U_KEY_COLOR);
    sb_addf(&b, "uniform float %s;\n", D3D_SHADER_U_KEY_EPSILON);
  }
  for (uint32_t i = 0; i < key->stage_count; ++i) {
    sb_addf(&b, "uniform sampler2D %s%u;\n", D3D_SHADER_U_TEX_PREFIX, i);
  }
  sb_addf(&b, "out vec4 out_color;\n");
  sb_addf(&b, "\nvoid main() {\n");
  sb_addf(&b, "  vec4 current = v_color;\n");
  for (uint32_t i = 0; i < key->stage_count; ++i) {
    sb_addf(&b, "  vec4 t%u = texture(%s%u, v_tex%u.xy);\n", i,
            D3D_SHADER_U_TEX_PREFIX, i, i);
  }
  if (key->color_key && key->stage_count > 0) {
    sb_addf(&b,
            "  if (%s && (t0.a == 0.0 ||\n"
            "      all(lessThan(abs(t0.rgb - %s), vec3(%s))))) discard;\n",
            D3D_SHADER_U_COLOR_KEY, D3D_SHADER_U_KEY_COLOR,
            D3D_SHADER_U_KEY_EPSILON);
  }
  for (uint32_t i = 0; i < key->stage_count; ++i) {
    sb_addf(&b, "  {\n");
    sb_addf(&b, "    vec4 c1 = ");
    emit_arg(&b, key->stage[i].color_arg1, i);
    sb_addf(&b, ";\n    vec4 c2 = ");
    emit_arg(&b, key->stage[i].color_arg2, i);
    sb_addf(&b, ";\n");
    emit_color_op(&b, key, i);
    sb_addf(&b, "    float a1 = ");
    emit_arg(&b, key->stage[i].alpha_arg1, i);
    sb_addf(&b, ".a;\n    float a2 = ");
    emit_arg(&b, key->stage[i].alpha_arg2, i);
    sb_addf(&b, ".a;\n");
    sb_addf(&b, "    float as = current.a;\n");
    if (key->stage[i].alpha_op != D3DTOP_DISABLE) {
      sb_addf(&b, "    as = ");
      const uint32_t op = key->stage[i].alpha_op;
      switch (op) {
        case D3DTOP_SELECTARG1: sb_addf(&b, "a1"); break;
        case D3DTOP_SELECTARG2: sb_addf(&b, "a2"); break;
        case D3DTOP_MODULATE: sb_addf(&b, "a1 * a2"); break;
        case D3DTOP_MODULATE2X: sb_addf(&b, "a1 * a2 * 2.0"); break;
        case D3DTOP_MODULATE4X: sb_addf(&b, "a1 * a2 * 4.0"); break;
        case D3DTOP_ADD: sb_addf(&b, "a1 + a2"); break;
        case D3DTOP_ADDSIGNED: sb_addf(&b, "a1 + a2 - 0.5"); break;
        case D3DTOP_ADDSIGNED2X: sb_addf(&b, "(a1 + a2 - 0.5) * 2.0"); break;
        case D3DTOP_SUBTRACT: sb_addf(&b, "a1 - a2"); break;
        case D3DTOP_ADDSMOOTH: sb_addf(&b, "a1 + a2 - a1 * a2"); break;
        case D3DTOP_BLENDDIFFUSEALPHA:
          sb_addf(&b, "mix(a2, a1, v_color.a)");
          break;
        case D3DTOP_BLENDTEXTUREALPHA:
          sb_addf(&b, "mix(a2, a1, t%u.a)", i);
          break;
        case D3DTOP_BLENDFACTORALPHA:
          sb_addf(&b, "mix(a2, a1, %s.a)", D3D_SHADER_U_TFACTOR);
          break;
        case D3DTOP_BLENDTEXTUREALPHAPM:
          sb_addf(&b, "a1 + a2 * (1.0 - t%u.a)", i);
          break;
        case D3DTOP_BLENDCURRENTALPHA:
          sb_addf(&b, "mix(a2, a1, current.a)");
          break;
        case D3DTOP_PREMODULATE: sb_addf(&b, "a1 * a1 + a2"); break;
        case D3DTOP_MODULATEALPHA_ADDCOLOR: sb_addf(&b, "a1 + a1 * a2"); break;
        case D3DTOP_MODULATECOLOR_ADDALPHA: sb_addf(&b, "a1 * a2 + a1"); break;
        case D3DTOP_MODULATEINVALPHA_ADDCOLOR:
          sb_addf(&b, "a1 + (1.0 - a1) * a2");
          break;
        case D3DTOP_MODULATEINVCOLOR_ADDALPHA:
          sb_addf(&b, "(1.0 - a1) * a2 + a1");
          break;
        case D3DTOP_BUMPENVMAP:
        case D3DTOP_BUMPENVMAPLUMINANCE:
        case D3DTOP_DOTPRODUCT3:
          sb_addf(&b, "a1 * a2");
          break;
        default: sb_addf(&b, "a1 * a2"); break;
      }
      sb_addf(&b, ";\n");
    } else {
      sb_addf(&b, "    as = current.a;\n");
    }
    sb_addf(&b,
            "    current = vec4(clamp(cs, 0.0, 1.0), clamp(as, 0.0, 1.0));\n");
    sb_addf(&b, "  }\n");
  }
  sb_addf(&b, "  vec3 color = current.rgb;\n");
  if (key->specular_enable) {
    sb_addf(&b, "  color += v_specular.rgb;\n");
  }
  sb_addf(&b, "  color = clamp(color, 0.0, 1.0);\n");
  if (key->alpha_test && key->alpha_func != D3DCMP_ALWAYS) {
    const char* fmt = alpha_compare_op(key->alpha_func);
    if (fmt == NULL) {
      sb_addf(&b, "  if (false) discard;\n");
    } else if (strcmp(fmt, "false") == 0) {
      sb_addf(&b, "  discard;\n");
    } else {
      sb_addf(&b, "  if (!(");
      sb_addf(&b, fmt, D3D_SHADER_U_ALPHA_REF);
      sb_addf(&b, ")) discard;\n");
    }
  }
  if (key->fog_vertex_mode != D3DFOG_NONE) {
    sb_addf(&b, "  float fogf = v_fog;\n");
    sb_addf(&b, "  color = mix(%s, color, fogf);\n", D3D_SHADER_U_FOG_COLOR);
  } else if (key->fog_table_mode != D3DFOG_NONE) {
    sb_addf(&b, "  float fogd = gl_FragCoord.z;\n");
    if (key->fog_table_mode == D3DFOG_LINEAR) {
      sb_addf(&b,
              "  float fogf = clamp((%s - fogd) / max(%s - %s, 1e-6), 0.0, 1.0);\n",
              D3D_SHADER_U_FOG_END, D3D_SHADER_U_FOG_END,
              D3D_SHADER_U_FOG_START);
    } else if (key->fog_table_mode == D3DFOG_EXP) {
      sb_addf(&b, "  float fogf = clamp(exp(-%s * fogd), 0.0, 1.0);\n",
              D3D_SHADER_U_FOG_DENSITY);
    } else {
      sb_addf(&b,
              "  float fogf = clamp(exp(-(%s * fogd) * (%s * fogd)), 0.0, 1.0);\n",
              D3D_SHADER_U_FOG_DENSITY, D3D_SHADER_U_FOG_DENSITY);
    }
    sb_addf(&b, "  color = mix(%s, color, fogf);\n", D3D_SHADER_U_FOG_COLOR);
  }
  sb_addf(&b, "  out_color = vec4(color, current.a);\n");
  sb_addf(&b, "}\n");
  return sb_finish(&b);
}

bool d3d_shader_generate(const struct d3d_shader_key* key, char** vertex_src,
                         char** fragment_src) {
  *vertex_src = NULL;
  *fragment_src = NULL;
  char* vs = build_vertex_shader(key);
  char* fs = build_fragment_shader(key);
  if (!vs || !fs) {
    free(vs);
    free(fs);
    return false;
  }
  *vertex_src = vs;
  *fragment_src = fs;
  return true;
}
