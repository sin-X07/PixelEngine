#include "Menu3DModel.hpp"
#include "../Core/PathUtils.hpp"

#define CGLTF_IMPLEMENTATION
#include "../ThirdParty/cgltf/cgltf.h"

#include <SDL_image.h>
#include <SDL_opengl.h>
#include <limits>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <iostream>
#include <mutex>
#include <unordered_map>

namespace {

constexpr float kPi = 3.14159265358979323846f;

bool ContainsNoCase(const std::string& s, const std::string& needle) {
    if (needle.empty()) return false;
    auto it = std::search(s.begin(), s.end(), needle.begin(), needle.end(),
        [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != s.end();
}

// 材质名 → 调色槽。Quaternius 的两套角色材质命名不同，这里统一归一化：
//   Skin     皮肤（不参与换色）
//   Main     上衣/主体（Character_Main / Enemy_Red / Red）
//   Pants    裤子（Pants / DarkGrey）
//   Boots    靴子/手套（Black）
//   Gear     装具（Grey / Grey2 / LightGrey）
//   Wood     木质件（Wood / DarkWood）
Menu3DModel::Slot SlotOfMaterial(const std::string& name) {
    if (ContainsNoCase(name, "skin")) return Menu3DModel::Slot::Skin;
    if (ContainsNoCase(name, "character_main") ||
        ContainsNoCase(name, "enemy_red") ||
        (!name.empty() && ContainsNoCase(name, "red") && !ContainsNoCase(name, "dark")))
        return Menu3DModel::Slot::Main;
    if (ContainsNoCase(name, "pants") || ContainsNoCase(name, "darkgrey"))
        return Menu3DModel::Slot::Pants;
    if (ContainsNoCase(name, "black")) return Menu3DModel::Slot::Boots;
    if (ContainsNoCase(name, "wood")) return Menu3DModel::Slot::Wood;
    return Menu3DModel::Slot::Gear;
}

} // namespace

Menu3DModel::Mat4 Menu3DModel::Identity() {
    return Mat4{};
}

Menu3DModel::Mat4 Menu3DModel::Multiply(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[k * 4 + row] * b.m[c * 4 + k];
            }
            r.m[c * 4 + row] = sum;
        }
    }
    return r;
}

Menu3DModel::Mat4 Menu3DModel::FromTRS(const Vec3& t, const Quat& r, const Vec3& s) {
    const float xx = r.x * r.x, yy = r.y * r.y, zz = r.z * r.z;
    const float xy = r.x * r.y, xz = r.x * r.z, yz = r.y * r.z;
    const float wx = r.w * r.x, wy = r.w * r.y, wz = r.w * r.z;

    Mat4 m;
    m.m[0]  = (1.0f - 2.0f * (yy + zz)) * s.x;
    m.m[1]  = (2.0f * (xy + wz)) * s.x;
    m.m[2]  = (2.0f * (xz - wy)) * s.x;
    m.m[3]  = 0.0f;
    m.m[4]  = (2.0f * (xy - wz)) * s.y;
    m.m[5]  = (1.0f - 2.0f * (xx + zz)) * s.y;
    m.m[6]  = (2.0f * (yz + wx)) * s.y;
    m.m[7]  = 0.0f;
    m.m[8]  = (2.0f * (xz + wy)) * s.z;
    m.m[9]  = (2.0f * (yz - wx)) * s.z;
    m.m[10] = (1.0f - 2.0f * (xx + yy)) * s.z;
    m.m[11] = 0.0f;
    m.m[12] = t.x;
    m.m[13] = t.y;
    m.m[14] = t.z;
    m.m[15] = 1.0f;
    return m;
}

Menu3DModel::Vec3 Menu3DModel::TransformPoint(const Mat4& m, const Vec3& p) {
    return Vec3{
        m.m[0] * p.x + m.m[4] * p.y + m.m[8]  * p.z + m.m[12],
        m.m[1] * p.x + m.m[5] * p.y + m.m[9]  * p.z + m.m[13],
        m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]
    };
}

Menu3DModel::Vec3 Menu3DModel::TransformDir(const Mat4& m, const Vec3& v) {
    return Vec3{
        m.m[0] * v.x + m.m[4] * v.y + m.m[8]  * v.z,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9]  * v.z,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z
    };
}

Menu3DModel::Vec3 Menu3DModel::Normalize(const Vec3& v) {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-6f) return Vec3{ 0, 0, 0 };
    return Vec3{ v.x / len, v.y / len, v.z / len };
}

Menu3DModel::Quat Menu3DModel::Normalize(const Quat& q) {
    const float len = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len < 1e-6f) return Quat{};
    return Quat{ q.x / len, q.y / len, q.z / len, q.w / len };
}

Menu3DModel::Quat Menu3DModel::Slerp(const Quat& a, const Quat& b, float t) {
    Quat q1 = a;
    Quat q2 = b;
    float dot = q1.x * q2.x + q1.y * q2.y + q1.z * q2.z + q1.w * q2.w;
    if (dot < 0.0f) {
        q2 = Quat{ -q2.x, -q2.y, -q2.z, -q2.w };
        dot = -dot;
    }
    if (dot > 0.9995f) {
        return Normalize(Quat{
            q1.x + (q2.x - q1.x) * t,
            q1.y + (q2.y - q1.y) * t,
            q1.z + (q2.z - q1.z) * t,
            q1.w + (q2.w - q1.w) * t
        });
    }
    const float theta0 = std::acos(std::clamp(dot, -1.0f, 1.0f));
    const float theta = theta0 * t;
    const float sinTheta = std::sin(theta);
    const float sinTheta0 = std::sin(theta0);
    const float s0 = std::cos(theta) - dot * sinTheta / sinTheta0;
    const float s1 = sinTheta / sinTheta0;
    return Quat{
        q1.x * s0 + q2.x * s1,
        q1.y * s0 + q2.y * s1,
        q1.z * s0 + q2.z * s1,
        q1.w * s0 + q2.w * s1
    };
}

Menu3DModel::SharedTextureSet::~SharedTextureSet() {
    if (context && context == SDL_GL_GetCurrentContext()) {
        for (const auto& tex : textures) {
            if (tex.handle) glDeleteTextures(1, &tex.handle);
        }
    }
    textures.clear();
    context = nullptr;
}

Menu3DModel::~Menu3DModel() { ReleaseTextures(); }

void Menu3DModel::ReleaseTextures() {
    textureSet_.reset();
}

bool Menu3DModel::CloneFrom(const Menu3DModel& source) {
    if (!source.ready_) return false;
    ReleaseTextures();
    ready_ = true;
    lastError_.clear();
    textureSet_ = source.textureSet_;
    meshes_ = source.meshes_;
    nodes_ = source.nodes_;
    skins_ = source.skins_;
    animations_ = source.animations_;
    roots_ = source.roots_;
    animationIndex_ = source.animationIndex_;
    animationName_ = source.animationName_;
    animationTime_ = source.animationTime_;
    minY_ = source.minY_;
    horizontalRadius_ = source.horizontalRadius_;
    horizontalRadiusDirty_ = source.horizontalRadiusDirty_;
    tint_ = source.tint_;
    bluePalette_ = source.bluePalette_;
    unlit_ = source.unlit_;
    slotColor_ = source.slotColor_;
    solidColorSet_ = source.solidColorSet_;
    solidColor_ = source.solidColor_;
    return true;
}

bool Menu3DModel::Load(const std::string& path, const std::string& preferredAnimation) {
    ReleaseTextures();
    textureSet_ = std::make_shared<SharedTextureSet>();
    horizontalRadiusDirty_ = true;
    horizontalRadius_ = 0;
    ready_ = false;
    lastError_.clear();
    meshes_.clear();
    nodes_.clear();
    skins_.clear();
    animations_.clear();
    roots_.clear();
    animationIndex_ = -1;
    animationTime_ = 0.0f;
    animationName_.clear();

    cgltf_options options{};
    cgltf_data* data = nullptr;
    const std::string resolved = PathUtils::ResolveProjectFile(path);

    // 自己读文件再 cgltf_parse：cgltf_parse_file 用的是 fopen，Windows 下
    // 路径含非 ASCII（例如 C:\Users\中文名\...）会直接失败。
    // bytes 必须在整个 Load 期间存活：cgltf 的字符串/视图指向这块内存。
    std::vector<uint8_t> bytes;
    if (!PathUtils::ReadFileBytes(resolved, bytes) || bytes.empty()) {
        lastError_ = "读取模型文件失败: " + resolved;
        return false;
    }
    cgltf_result result = cgltf_parse(&options, bytes.data(), bytes.size(), &data);
    if (result != cgltf_result_success || !data) {
        lastError_ = "cgltf_parse failed: " + resolved;
        return false;
    }
    // 模型内嵌 base64 buffer（data: URI），不会再去读外部文件；
    // 仍传入路径以便将来支持外置 .bin。
    result = cgltf_load_buffers(&options, data, resolved.c_str());
    if (result != cgltf_result_success) {
        lastError_ = "cgltf_load_buffers failed";
        cgltf_free(data);
        return false;
    }

    std::unordered_map<const cgltf_node*, int> nodeIndex;
    nodeIndex.reserve(data->nodes_count);
    for (size_t i = 0; i < data->nodes_count; ++i) {
        nodeIndex[&data->nodes[i]] = static_cast<int>(i);
    }

    nodes_.resize(data->nodes_count);
    for (size_t i = 0; i < data->nodes_count; ++i) {
        const cgltf_node& src = data->nodes[i];
        Node& dst = nodes_[i];
        dst.name = src.name ? src.name : "";
        dst.visible = true;
        dst.baseT = Vec3{ 0, 0, 0 };
        dst.baseR = Quat{};
        dst.baseS = Vec3{ 1, 1, 1 };
        if (src.has_translation) dst.baseT = Vec3{ src.translation[0], src.translation[1], src.translation[2] };
        if (src.has_rotation) dst.baseR = Quat{ src.rotation[0], src.rotation[1], src.rotation[2], src.rotation[3] };
        if (src.has_scale) dst.baseS = Vec3{ src.scale[0], src.scale[1], src.scale[2] };
        if (src.has_matrix) {
            dst.hasBaseMatrix = true;
            std::memcpy(dst.baseLocal.m, src.matrix, sizeof(float) * 16);
        } else {
            dst.baseLocal = FromTRS(dst.baseT, dst.baseR, dst.baseS);
        }
        dst.curT = dst.baseT;
        dst.curR = dst.baseR;
        dst.curS = dst.baseS;
        dst.local = dst.baseLocal;
        dst.world = Identity();

        if (src.mesh) {
            // 建立 cgltf mesh -> 本地 mesh 的映射（按指针在数组中的位置）
            dst.mesh = static_cast<int>(src.mesh - data->meshes);
        }
        if (src.skin) {
            dst.skin = static_cast<int>(src.skin - data->skins);
        }
        for (size_t c = 0; c < src.children_count; ++c) {
            auto it = nodeIndex.find(src.children[c]);
            if (it != nodeIndex.end()) dst.children.push_back(it->second);
        }
    }

    // 根节点
    {
        std::vector<bool> hasParent(nodes_.size(), false);
        for (const Node& n : nodes_) {
            for (int c : n.children) {
                if (c >= 0 && c < static_cast<int>(hasParent.size())) hasParent[c] = true;
            }
        }
        for (size_t i = 0; i < nodes_.size(); ++i) {
            if (!hasParent[i]) roots_.push_back(static_cast<int>(i));
        }
    }

    // Texture interpretation is part of the cache key. A glTF image may serve both roles.
    std::array<std::unordered_map<const cgltf_texture*, int>, 2> textureIndices;
    auto loadTexture = [&](const cgltf_texture& source, bool srgb) -> int {
        auto& cache = textureIndices[srgb];
        const auto found = cache.find(&source);
        if (found != cache.end()) return found->second;
        const auto* view = source.image ? source.image->buffer_view : nullptr;
        if (!view || !view->buffer || view->offset > view->buffer->size ||
            view->size > view->buffer->size - view->offset ||
            view->size > static_cast<size_t>(std::numeric_limits<int>::max())) return -1;
        const auto* bytes = cgltf_buffer_view_data(view);
        if (!bytes || !view->size) return -1;
        SDL_RWops* input = SDL_RWFromConstMem(bytes, static_cast<int>(view->size));
        SDL_Surface* decoded = nullptr;
        if (input) {
            // SDL_image initializes shared decoder state while probing image formats.
            static std::mutex decoderMutex;
            const std::lock_guard<std::mutex> lock(decoderMutex);
            decoded = IMG_Load_RW(input, 1);
        }
        if (!decoded) return -1;
        std::shared_ptr<SDL_Surface> rgba(SDL_ConvertSurfaceFormat(decoded, SDL_PIXELFORMAT_RGBA32, 0),
                                          SDL_FreeSurface);
        SDL_FreeSurface(decoded);
        if (!rgba) return -1;
        const auto* sampler = source.sampler;
        if (!textureSet_) textureSet_ = std::make_shared<SharedTextureSet>();
        const int index = static_cast<int>(textureSet_->textures.size());
        textureSet_->textures.push_back({std::move(rgba),
            sampler ? static_cast<int>(sampler->wrap_s) : GL_REPEAT,
            sampler ? static_cast<int>(sampler->wrap_t) : GL_REPEAT,
            sampler && sampler->min_filter ? static_cast<int>(sampler->min_filter) : GL_LINEAR_MIPMAP_LINEAR,
            sampler && sampler->mag_filter ? static_cast<int>(sampler->mag_filter) : GL_LINEAR,
            srgb});
        cache.emplace(&source, index);
        return index;
    };

    // mesh
    meshes_.resize(data->meshes_count);
    for (size_t mi = 0; mi < data->meshes_count; ++mi) {
        const cgltf_mesh& cm = data->meshes[mi];
        Mesh& mesh = meshes_[mi];
        for (size_t pi = 0; pi < cm.primitives_count; ++pi) {
            const cgltf_primitive& cp = cm.primitives[pi];
            if (cp.type != cgltf_primitive_type_triangles) continue;

            const cgltf_accessor* posAcc = nullptr;
            const cgltf_accessor* normAcc = nullptr;
            const cgltf_accessor* jointAcc = nullptr;
            const cgltf_accessor* weightAcc = nullptr;
            for (size_t ai = 0; ai < cp.attributes_count; ++ai) {
                const cgltf_attribute& attr = cp.attributes[ai];
                if (attr.type == cgltf_attribute_type_position) posAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) normAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_joints) jointAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_weights) weightAcc = attr.data;
            }
            if (!posAcc) continue;

            Primitive prim;
            if (cp.material) {
                const auto& base = cp.material->pbr_metallic_roughness.base_color_texture;
                if (base.texture && base.texture->image && base.texture->image->buffer_view) {
                    const auto* uv = cgltf_find_accessor(&cp, cgltf_attribute_type_texcoord, base.texcoord);
                    prim.texture = loadTexture(*base.texture, true);
                    if (!uv || uv->count != posAcc->count || prim.texture < 0) {
                        lastError_ = "Invalid embedded base-colour image or UV coordinates: " + resolved;
                        cgltf_free(data);
                        return false;
                    }
                    prim.uv.resize(posAcc->count);
                    for (size_t i = 0; i < uv->count; ++i)
                        cgltf_accessor_read_float(uv, i, prim.uv[i].data(), 2);
                    if (base.texture->image->name) {
                        const std::string label = std::string("PixelEngine AO fallback: ") + base.texture->image->name;
                        for (size_t i = 0; i < data->textures_count; ++i) {
                            const auto& candidate = data->textures[i];
                            if (candidate.name && label == candidate.name) {
                                prim.bakedTexture = loadTexture(candidate, true);
                                break;
                            }
                        }
                    }
                }
                const auto& mat = *cp.material;
                const cgltf_texture_view* maps[] = {&mat.pbr_metallic_roughness.metallic_roughness_texture,
                                                   &mat.occlusion_texture, &mat.normal_texture};
                for (size_t index = 0; index < prim.dataMaps.size(); ++index) {
                    const auto& map = *maps[index];
                    if (!map.texture) continue;
                    const auto* uv = cgltf_find_accessor(&cp, cgltf_attribute_type_texcoord, map.texcoord);
                    if (!uv || uv->count != posAcc->count) continue;
                    auto& dst = prim.dataMaps[index];
                    dst.texture = loadTexture(*map.texture, false);
                    if (dst.texture < 0) continue;
                    dst.uv.resize(uv->count);
                    for (size_t i = 0; i < uv->count; ++i)
                        cgltf_accessor_read_float(uv, i, dst.uv[i].data(), 2);
                }
                if (mat.occlusion_texture.texture) prim.occlusionStrength = mat.occlusion_texture.scale;
                if (mat.normal_texture.texture) prim.normalScale = mat.normal_texture.scale;
            }
            prim.vertices.resize(posAcc->count);
            for (size_t vi = 0; vi < posAcc->count; ++vi) {
                float p[3] = { 0, 0, 0 };
                cgltf_accessor_read_float(posAcc, vi, p, 3);
                prim.vertices[vi].pos = Vec3{ p[0], p[1], p[2] };
                if (normAcc) {
                    float n[3] = { 0, 1, 0 };
                    cgltf_accessor_read_float(normAcc, vi, n, 3);
                    prim.vertices[vi].normal = Normalize(Vec3{ n[0], n[1], n[2] });
                }
                if (jointAcc) {
                    cgltf_uint j[4] = { 0, 0, 0, 0 };
                    cgltf_accessor_read_uint(jointAcc, vi, j, 4);
                    for (int k = 0; k < 4; ++k) prim.vertices[vi].joints[k] = static_cast<int>(j[k]);
                }
                if (weightAcc) {
                    float w[4] = { 1, 0, 0, 0 };
                    cgltf_accessor_read_float(weightAcc, vi, w, 4);
                    for (int k = 0; k < 4; ++k) prim.vertices[vi].weights[k] = w[k];
                }
            }
            if (cp.indices) {
                prim.indices.resize(cp.indices->count);
                for (size_t ii = 0; ii < cp.indices->count; ++ii) {
                    prim.indices[ii] = static_cast<uint32_t>(cgltf_accessor_read_index(cp.indices, ii));
                }
            } else {
                prim.indices.resize(prim.vertices.size());
                for (size_t ii = 0; ii < prim.vertices.size(); ++ii) prim.indices[ii] = static_cast<uint32_t>(ii);
            }
            if (std::any_of(prim.indices.begin(), prim.indices.end(),
                            [&](uint32_t i) { return i >= prim.vertices.size(); })) {
                lastError_ = "Invalid triangle index: " + resolved;
                cgltf_free(data);
                return false;
            }
            prim.skinnedPos.resize(prim.vertices.size());
            prim.skinnedNormal.resize(prim.vertices.size());

            if (cp.material) {
                const auto& pbr = cp.material->pbr_metallic_roughness;
                if (cp.material->has_pbr_metallic_roughness) {
                    prim.metallic = std::clamp(pbr.metallic_factor, 0.0f, 1.0f);
                    prim.roughness = std::clamp(pbr.roughness_factor, 0.0f, 1.0f);
                }
                const float* c = pbr.base_color_factor;
                prim.color = Vec4{ c[0], c[1], c[2], c[3] };
                prim.alphaBlend = cp.material->alpha_mode == cgltf_alpha_mode_blend;
                prim.doubleSided = cp.material->double_sided;
                prim.isSkin = cp.material->name && ContainsNoCase(cp.material->name, "skin");
                prim.materialName = cp.material->name ? cp.material->name : "";
                prim.slot = SlotOfMaterial(prim.materialName);
            } else {
                // Chickensoft 的 GLB 没有材质，给一个偏黄的暖色
                prim.color = Vec4{ 0.94f, 0.62f, 0.12f, 1.0f };
            }
            mesh.primitives.push_back(std::move(prim));
        }
    }

    // CPU-skinned positions are cached in Mesh. Each node needs its own cache,
    // even when glTF instances share the source mesh (held/stowed weapons).
    std::vector<bool> meshUsed(meshes_.size(), false);
    for (Node& node : nodes_) {
        if (node.mesh < 0 || node.mesh >= static_cast<int>(meshUsed.size())) continue;
        if (meshUsed[node.mesh]) {
            Mesh instance = meshes_[node.mesh];
            node.mesh = static_cast<int>(meshes_.size());
            meshes_.push_back(std::move(instance));
        } else {
            meshUsed[node.mesh] = true;
        }
    }

    // skins
    skins_.resize(data->skins_count);
    for (size_t si = 0; si < data->skins_count; ++si) {
        const cgltf_skin& cs = data->skins[si];
        Skin& skin = skins_[si];
        skin.joints.reserve(cs.joints_count);
        for (size_t j = 0; j < cs.joints_count; ++j) {
            auto it = nodeIndex.find(cs.joints[j]);
            skin.joints.push_back(it == nodeIndex.end() ? -1 : it->second);
        }
        if (cs.inverse_bind_matrices) {
            skin.inverseBind.resize(cs.joints_count);
            for (size_t j = 0; j < cs.joints_count; ++j) {
                float m[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
                cgltf_accessor_read_float(cs.inverse_bind_matrices, j, m, 16);
                std::memcpy(skin.inverseBind[j].m, m, sizeof(m));
            }
        } else {
            skin.inverseBind.assign(cs.joints_count, Identity());
        }
    }

    // animations
    animations_.reserve(data->animations_count);
    for (size_t ai = 0; ai < data->animations_count; ++ai) {
        const cgltf_animation& ca = data->animations[ai];
        Animation anim;
        anim.name = ca.name ? ca.name : "";
        for (size_t ci = 0; ci < ca.channels_count; ++ci) {
            const cgltf_animation_channel& cc = ca.channels[ci];
            if (!cc.target_node || !cc.sampler) continue;
            auto it = nodeIndex.find(cc.target_node);
            if (it == nodeIndex.end()) continue;
            int components = 0;
            int path = 0;
            if (cc.target_path == cgltf_animation_path_type_translation) { path = 0; components = 3; }
            else if (cc.target_path == cgltf_animation_path_type_rotation) { path = 1; components = 4; }
            else if (cc.target_path == cgltf_animation_path_type_scale) { path = 2; components = 3; }
            else continue;

            const cgltf_accessor* input = cc.sampler->input;
            const cgltf_accessor* output = cc.sampler->output;
            if (!input || !output) continue;

            const size_t keyCount = std::min(input->count, output->count);
            if (keyCount == 0) continue;

            Channel channel;
            channel.node = it->second;
            channel.path = path;
            channel.components = components;
            channel.times.resize(keyCount);
            for (size_t k = 0; k < keyCount; ++k) {
                float t = 0.0f;
                cgltf_accessor_read_float(input, k, &t, 1);
                channel.times[k] = t;
                anim.duration = std::max(anim.duration, t);
            }
            channel.values.resize(keyCount * components);
            for (size_t k = 0; k < keyCount; ++k) {
                float v[4] = { 0, 0, 0, 0 };
                cgltf_accessor_read_float(output, k, v, components);
                for (int c = 0; c < components; ++c) {
                    channel.values[k * components + c] = v[c];
                }
            }
            anim.channels.push_back(std::move(channel));
        }
        if (anim.duration > 0.0f) animations_.push_back(std::move(anim));
    }

    // 选择动画
    if (!animations_.empty()) {
        int chosen = -1;
        if (!preferredAnimation.empty()) {
            for (size_t i = 0; i < animations_.size(); ++i) {
                if (animations_[i].name == preferredAnimation) { chosen = static_cast<int>(i); break; }
            }
            for (size_t i = 0; i < animations_.size(); ++i) {
                if (chosen >= 0) break;
                if (ContainsNoCase(animations_[i].name, preferredAnimation)) { chosen = static_cast<int>(i); break; }
            }
        }
        if (chosen < 0) {
            for (size_t i = 0; i < animations_.size(); ++i) {
                if (ContainsNoCase(animations_[i].name, "idle")) { chosen = static_cast<int>(i); break; }
            }
        }
        if (chosen < 0) chosen = 0;
        animationIndex_ = chosen;
        animationName_ = animations_[chosen].name;
    }

    cgltf_free(data);

    // 初始化世界矩阵 + 首帧蒙皮
    for (int r : roots_) ComputeWorld(r, Identity());
    SkinPrimitives();
    ready_ = true;
    return true;
}

void Menu3DModel::ComputeWorld(int nodeIndex, const Mat4& parent) {
    if (nodeIndex < 0 || nodeIndex >= static_cast<int>(nodes_.size())) return;
    Node& node = nodes_[nodeIndex];
    node.world = Multiply(parent, node.local);
    for (int c : node.children) ComputeWorld(c, node.world);
}

bool Menu3DModel::PlayAnimation(const std::string& name) {
    if (name.empty()) return false;
    int chosen = -1;
    for (size_t i = 0; i < animations_.size(); ++i) {
        if (animations_[i].name == name) {
            chosen = static_cast<int>(i);
            break;
        }
    }
    // Legacy callers accept partial names. Authored menu IDs must match exactly.
    if (chosen < 0 && name.rfind("Menu_", 0) != 0) {
        for (size_t i = 0; i < animations_.size(); ++i) {
            if (ContainsNoCase(animations_[i].name, name)) {
                chosen = static_cast<int>(i);
                break;
            }
        }
    }
    if (chosen < 0) return false;
    animationIndex_ = chosen;
    animationName_ = animations_[chosen].name;
    animationTime_ = 0.0f;
    SampleAnimation(0.0f);
    for (int r : roots_) ComputeWorld(r, Identity());
    SkinPrimitives();
    return true;
}

void Menu3DModel::SampleAnimation(float time) {
    for (Node& n : nodes_) {
        n.curT = n.baseT;
        n.curR = n.baseR;
        n.curS = n.baseS;
    }
    if (animationIndex_ < 0 || animationIndex_ >= static_cast<int>(animations_.size())) {
        for (Node& n : nodes_) n.local = n.baseLocal;
        return;
    }

    const Animation& anim = animations_[animationIndex_];
    for (const Channel& ch : anim.channels) {
        if (ch.node < 0 || ch.node >= static_cast<int>(nodes_.size())) continue;
        if (ch.times.empty() || ch.values.empty()) continue;

        size_t i0 = 0, i1 = 0;
        float t = 0.0f;
        if (time <= ch.times.front()) {
            i0 = i1 = 0;
        } else if (time >= ch.times.back()) {
            i0 = i1 = ch.times.size() - 1;
        } else {
            auto it = std::upper_bound(ch.times.begin(), ch.times.end(), time);
            i1 = static_cast<size_t>(it - ch.times.begin());
            i0 = i1 - 1;
            const float span = ch.times[i1] - ch.times[i0];
            t = span > 1e-6f ? (time - ch.times[i0]) / span : 0.0f;
        }

        const float* a = &ch.values[i0 * ch.components];
        const float* b = &ch.values[i1 * ch.components];
        Node& node = nodes_[ch.node];
        if (ch.path == 0) {
            node.curT = Vec3{
                a[0] + (b[0] - a[0]) * t,
                a[1] + (b[1] - a[1]) * t,
                a[2] + (b[2] - a[2]) * t
            };
        } else if (ch.path == 1) {
            Quat qa{ a[0], a[1], a[2], a[3] };
            Quat qb{ b[0], b[1], b[2], b[3] };
            node.curR = Slerp(qa, qb, t);
        } else if (ch.path == 2) {
            node.curS = Vec3{
                a[0] + (b[0] - a[0]) * t,
                a[1] + (b[1] - a[1]) * t,
                a[2] + (b[2] - a[2]) * t
            };
        }
    }

    for (Node& n : nodes_) {
        n.local = n.hasBaseMatrix ? n.baseLocal : FromTRS(n.curT, n.curR, n.curS);
    }
}

void Menu3DModel::Update(float dt) {
    if (!ready_) return;
    if (animationIndex_ >= 0 && animationIndex_ < static_cast<int>(animations_.size())) {
        const float duration = animations_[animationIndex_].duration;
        animationTime_ += dt;
        if (duration > 0.0f) animationTime_ = std::fmod(animationTime_, duration);
        SampleAnimation(animationTime_);
    } else {
        SampleAnimation(0.0f);
    }
    for (int r : roots_) ComputeWorld(r, Identity());
    SkinPrimitives();
}

void Menu3DModel::SkinPrimitives() {
    horizontalRadiusDirty_ = true;
    float minY = 1e30f;
    for (Node& node : nodes_) {
        if (!node.visible) continue;
        if (node.mesh < 0 || node.mesh >= static_cast<int>(meshes_.size())) continue;
        const Mesh& mesh = meshes_[node.mesh];
        const Skin* skin = (node.skin >= 0 && node.skin < static_cast<int>(skins_.size()))
            ? &skins_[node.skin] : nullptr;

        // Textured environments have one large static mesh and small moving foliage.
        const bool hasTextures = textureSet_ && !textureSet_->textures.empty();
        const bool rigidEnvironment = hasTextures && !skin;
        if (rigidEnvironment && node.rigidCacheValid &&
            std::memcmp(node.cachedWorld.m,node.world.m,sizeof(node.world.m)) == 0) {
            if (node.visible && !node.colorExcluded) minY = std::min(minY,node.cachedMinY);
            continue;
        }
        float nodeMinY = 1e30f;
        auto& jointMatrices = jointMatricesScratch_;
        jointMatrices.clear();
        if (skin) {
            jointMatrices.resize(skin->joints.size());
            for (size_t j = 0; j < skin->joints.size(); ++j) {
                const int ni = skin->joints[j];
                const Mat4& inv = (j < skin->inverseBind.size()) ? skin->inverseBind[j] : Identity();
                const Mat4& world = (ni >= 0 && ni < static_cast<int>(nodes_.size()))
                    ? nodes_[ni].world : Identity();
                jointMatrices[j] = Multiply(world, inv);
            }
        }

        for (const Primitive& prim : mesh.primitives) {
            Primitive& dst = const_cast<Primitive&>(prim);
            for (size_t vi = 0; vi < prim.vertices.size(); ++vi) {
                const Vertex& v = prim.vertices[vi];
                if (skin && !jointMatrices.empty()) {
                    Vec3 p{ 0, 0, 0 };
                    Vec3 n{ 0, 0, 0 };
                    float totalWeight = 0.0f;
                    for (int k = 0; k < 4; ++k) {
                        const float w = v.weights[k];
                        if (w <= 0.0f) continue;
                        const int joint = v.joints[k];
                        if (joint < 0 || joint >= static_cast<int>(jointMatrices.size())) continue;
                        const Mat4& jm = jointMatrices[joint];
                        const Vec3 tp = TransformPoint(jm, v.pos);
                        const Vec3 tn = TransformDir(jm, v.normal);
                        p.x += tp.x * w; p.y += tp.y * w; p.z += tp.z * w;
                        n.x += tn.x * w; n.y += tn.y * w; n.z += tn.z * w;
                        totalWeight += w;
                    }
                    if (totalWeight > 1e-6f) {
                        dst.skinnedPos[vi] = Vec3{ p.x / totalWeight, p.y / totalWeight, p.z / totalWeight };
                        dst.skinnedNormal[vi] = Normalize(n);
                    } else {
                        dst.skinnedPos[vi] = Vec3{ 0, 0, 0 };
                        dst.skinnedNormal[vi] = Vec3{ 0, 1, 0 };
                    }
                } else {
                    dst.skinnedPos[vi] = TransformPoint(node.world, v.pos);
                    dst.skinnedNormal[vi] = Normalize(TransformDir(node.world, v.normal));
                }
                // Hidden and attached geometry must not lift the feet off the floor.
                nodeMinY = std::min(nodeMinY, dst.skinnedPos[vi].y);
            }
            if (prim.dataMaps[2].texture >= 0) UpdateTangents(dst);
        }
        if (node.visible && !node.colorExcluded) minY = std::min(minY, nodeMinY);
        if (rigidEnvironment) {
            node.cachedWorld = node.world;
            node.cachedMinY = nodeMinY;
            node.rigidCacheValid = true;
        }
    }
    minY_ = (minY > 1e29f) ? 0.0f : minY;
}

void Menu3DModel::Draw(float scale, float yOffset, float yawDegrees, float opacity) const {
    if (!ready_ || opacity <= 0.001f) return;
    glPushMatrix();
    // 蒙皮后取最低点贴地，避免走路动画时脚底穿进地面
    glTranslatef(0.0f, yOffset - minY_ * scale, 0.0f);
    glRotatef(yawDegrees, 0.0f, 1.0f, 0.0f);
    glScalef(scale, scale, scale);

    DrawRaw(opacity);

    glPopMatrix();
}

// 只画顶点，不施加「贴地 + 缩放 + 朝向」的外层变换。
// 角色/小鸡的 Draw 内部调用它；配件则用 DrawAttached 在骨骼处直接调用它。
void Menu3DModel::UpdateTangents(Primitive& prim) {
    const auto sub = [](Vec3 a, Vec3 b) { return Vec3{a.x-b.x, a.y-b.y, a.z-b.z}; };
    const auto cross = [](Vec3 a, Vec3 b) {
        return Vec3{a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
    };
    const auto dot = [](Vec3 a, Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; };
    const auto add = [](Vec3& sum, Vec3 v) { sum.x+=v.x; sum.y+=v.y; sum.z+=v.z; };
    const auto& uv = prim.dataMaps[2].uv;
    tangentScratch_.assign(uv.size(), Vec3{0.0f, 0.0f, 0.0f});
    bitangentScratch_.assign(uv.size(), Vec3{0.0f, 0.0f, 0.0f});
    auto& tangent = tangentScratch_;
    auto& bitangent = bitangentScratch_;
    for (size_t i = 0; i + 2 < prim.indices.size(); i += 3) {
        const uint32_t a = prim.indices[i], b = prim.indices[i+1], c = prim.indices[i+2];
        const Vec3 e1 = sub(prim.skinnedPos[b], prim.skinnedPos[a]);
        const Vec3 e2 = sub(prim.skinnedPos[c], prim.skinnedPos[a]);
        const float u = uv[b][0]-uv[a][0], v = uv[b][1]-uv[a][1];
        const float s = uv[c][0]-uv[a][0], t = uv[c][1]-uv[a][1];
        const float det = u*t-v*s;
        if (std::abs(det) < 1e-8f) continue;
        const Vec3 T{(t*e1.x-v*e2.x)/det, (t*e1.y-v*e2.y)/det, (t*e1.z-v*e2.z)/det};
        const Vec3 B{(u*e2.x-s*e1.x)/det, (u*e2.y-s*e1.y)/det, (u*e2.z-s*e1.z)/det};
        for (uint32_t k : {a,b,c}) { add(tangent[k], T); add(bitangent[k], B); }
    }
    prim.tangents.resize(uv.size());
    for (size_t i = 0; i < uv.size(); ++i) {
        const Vec3 n = prim.skinnedNormal[i];
        const float projection = dot(n, tangent[i]);
        Vec3 t = sub(tangent[i], {n.x*projection, n.y*projection, n.z*projection});
        if (dot(t,t) < 1e-8f) t = cross(n, std::abs(n.y) < .9f ? Vec3{0,1,0} : Vec3{1,0,0});
        t = Normalize(t);
        prim.tangents[i] = {t.x,t.y,t.z,dot(cross(n,t),bitangent[i]) < 0 ? -1.0f : 1.0f};
    }
}

void Menu3DModel::DrawDepth() const {
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glEnableClientState(GL_VERTEX_ARRAY);
    for (const auto& node : nodes_) {
        if (!node.visible || node.mesh < 0) continue;
        for (const auto& prim : meshes_[node.mesh].primitives) {
            if (prim.alphaBlend) continue;
            glVertexPointer(3, GL_FLOAT, sizeof(Vec3), prim.skinnedPos.data());
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.indices.size()),
                           GL_UNSIGNED_INT, prim.indices.data());
        }
    }
    glPopClientAttrib();
}

void Menu3DModel::DrawRaw(float opacity, const SurfaceUniforms* surface) const {
    if (!ready_ || opacity <= 0.001f) return;
    const float alpha = std::clamp(opacity, 0.0f, 1.0f);
    const bool depthWrite = alpha >= 0.999f;
    if (!depthWrite) {
        glEnable(GL_BLEND);
        glDepthMask(GL_FALSE);
    }
    glPushAttrib(GL_LIGHTING_BIT);
    if (unlit_) glDisable(GL_LIGHTING);

    const bool hasTextures = textureSet_ && !textureSet_->textures.empty();
    if (surface || hasTextures) {
        DrawTexturedModel(alpha, surface);
    } else {
        glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
        glEnableClientState(GL_VERTEX_ARRAY);
        glEnableClientState(GL_NORMAL_ARRAY);
        for (const Node& node : nodes_) {
            if (!node.visible) continue;
            if (node.mesh < 0 || node.mesh >= static_cast<int>(meshes_.size())) continue;
            const Mesh& mesh = meshes_[node.mesh];
            for (const Primitive& prim : mesh.primitives) {
                if (prim.indices.empty() || prim.skinnedPos.empty()) continue;
                ApplyPrimitiveColor(prim, alpha, !node.colorExcluded);
                glVertexPointer(3, GL_FLOAT, sizeof(Vec3), prim.skinnedPos.data());
                glNormalPointer(GL_FLOAT, sizeof(Vec3), prim.skinnedNormal.data());
                glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.indices.size()),
                               GL_UNSIGNED_INT, prim.indices.data());
            }
        }
        glPopClientAttrib();
    }

    glPopAttrib();
    if (!depthWrite) glDepthMask(GL_TRUE);
}

void Menu3DModel::DrawTexturedModel(float alpha, const SurfaceUniforms* surface) const {
    static const auto activeTexture = reinterpret_cast<PFNGLACTIVETEXTUREPROC>(SDL_GL_GetProcAddress("glActiveTexture"));
    static const auto clientActiveTexture = reinterpret_cast<PFNGLCLIENTACTIVETEXTUREARBPROC>(SDL_GL_GetProcAddress("glClientActiveTexture"));
    static const auto uniform4f = reinterpret_cast<PFNGLUNIFORM4FPROC>(SDL_GL_GetProcAddress("glUniform4f"));
    static const auto uniform1i = reinterpret_cast<PFNGLUNIFORM1IPROC>(SDL_GL_GetProcAddress("glUniform1i"));
    glPushAttrib(GL_TEXTURE_BIT);
    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT | GL_CLIENT_PIXEL_STORE_BIT);
    constexpr GLenum textureMaxAnisotropy = 0x84FE;
    constexpr GLenum maxTextureMaxAnisotropy = 0x84FF;
    constexpr GLint srgb8Alpha8 = 0x8C43;
    if (textureSet_ && !textureSet_->context && !textureSet_->textures.empty()) {
        textureSet_->context = SDL_GL_GetCurrentContext();
        textureSet_->anisotropy = 1.0f;
        if (SDL_GL_ExtensionSupported("GL_EXT_texture_filter_anisotropic")) {
            glGetFloatv(maxTextureMaxAnisotropy, &textureSet_->anisotropy);
            textureSet_->anisotropy = std::min(8.0f, textureSet_->anisotropy);
        }
    }
    const auto bindTexture = [&](int index) {
        if (index < 0 || !textureSet_ || index >= static_cast<int>(textureSet_->textures.size())) {
            glBindTexture(GL_TEXTURE_2D, 0);
            return;
        }
        auto& tex = textureSet_->textures[index];
        if (tex.handle || !tex.pixels) {
            glBindTexture(GL_TEXTURE_2D, tex.handle);
            return;
        }
        glGenTextures(1, &tex.handle);
        glBindTexture(GL_TEXTURE_2D, tex.handle);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, tex.wrapS);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, tex.wrapT);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, tex.minFilter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, tex.magFilter);
        if (textureSet_->anisotropy > 1.0f) glTexParameterf(GL_TEXTURE_2D, textureMaxAnisotropy, textureSet_->anisotropy);
        constexpr GLenum generateMipmap = 0x8191;
        glTexParameteri(GL_TEXTURE_2D, generateMipmap, tex.minFilter > GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, tex.pixels->pitch / 4);
        glTexImage2D(GL_TEXTURE_2D, 0, tex.srgb ? srgb8Alpha8 : GL_RGBA8, tex.pixels->w, tex.pixels->h,
                     0, GL_RGBA, GL_UNSIGNED_BYTE, tex.pixels->pixels);
        tex.pixels.reset();
    };
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glEnableClientState(GL_VERTEX_ARRAY);
    glEnableClientState(GL_NORMAL_ARRAY);
    for (const Node& node : nodes_) {
        if (!node.visible || node.mesh < 0) continue;
        for (const auto& prim : meshes_[node.mesh].primitives) {
            if (prim.indices.empty()) continue;
            ApplyPrimitiveColor(prim, alpha, !node.colorExcluded);
            const int base = !surface && prim.bakedTexture >= 0 ? prim.bakedTexture : prim.texture;
            if (base >= 0) {
                glEnable(GL_TEXTURE_2D);
                bindTexture(base);
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                glTexCoordPointer(2, GL_FLOAT, 0, prim.uv.data());
            } else {
                glDisableClientState(GL_TEXTURE_COORD_ARRAY);
                glDisable(GL_TEXTURE_2D);
            }
            if (surface && uniform4f && activeTexture && clientActiveTexture) {
                uniform4f(surface->factors, prim.roughness, prim.metallic, prim.occlusionStrength, prim.normalScale);
                uniform4f(surface->maps, base >= 0, prim.dataMaps[0].texture >= 0,
                          prim.dataMaps[1].texture >= 0, prim.dataMaps[2].texture >= 0);
                if (surface->alphaBlend >= 0 && uniform1i) {
                    uniform1i(surface->alphaBlend, prim.alphaBlend ? 1 : 0);
                }
                for (size_t i = 0; i < prim.dataMaps.size(); ++i) {
                    const auto& map = prim.dataMaps[i];
                    const GLenum unit = GL_TEXTURE1 + static_cast<GLenum>(i);
                    activeTexture(unit);
                    clientActiveTexture(unit);
                    bindTexture(map.texture);
                    if (map.texture >= 0) {
                        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                        glTexCoordPointer(2, GL_FLOAT, 0, map.uv.data());
                    } else {
                        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
                    }
                }
                clientActiveTexture(GL_TEXTURE4);
                if (!prim.tangents.empty()) {
                    glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                    glTexCoordPointer(4, GL_FLOAT, sizeof(Vec4), prim.tangents.data());
                } else {
                    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
                }
                clientActiveTexture(GL_TEXTURE0);
                activeTexture(GL_TEXTURE0);
            }
            if (prim.alphaBlend) {
                // The asset orders transparent meshes behind-to-front after opaque scenery.
                glPushAttrib(GL_DEPTH_BUFFER_BIT | GL_POLYGON_BIT | GL_COLOR_BUFFER_BIT);
                glEnable(GL_BLEND);
                glDepthMask(GL_FALSE);
                if (!prim.doubleSided) {
                    glEnable(GL_CULL_FACE);
                    glCullFace(GL_BACK);
                }
            }
            glVertexPointer(3, GL_FLOAT, sizeof(Vec3), prim.skinnedPos.data());
            glNormalPointer(GL_FLOAT, sizeof(Vec3), prim.skinnedNormal.data());
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.indices.size()),
                           GL_UNSIGNED_INT, prim.indices.data());
            if (prim.alphaBlend) glPopAttrib();
        }
    }
    glPopClientAttrib();
    glPopAttrib();
}

void Menu3DModel::ApplyPrimitiveColor(const Primitive& prim, float alpha,
                                      bool allowSlot) const {
    float r = prim.color.x;
    float g = prim.color.y;
    float b = prim.color.z;

    if (solidColorSet_ && allowSlot &&
        (prim.materialName.empty() || ContainsNoCase(prim.materialName, "warm ivory"))) {
        // Tint feathers while preserving comb, beak, feet and accessories.
        r = solidColor_.x;
        g = solidColor_.y;
        b = solidColor_.z;
    } else {
        const int slot = static_cast<int>(prim.slot);
        if (allowSlot && !prim.isSkin && slot >= 0 &&
            slot < static_cast<int>(Slot::Count) && slotColor_[slot].set) {
            // 调色槽优先（角色换色）
            r = slotColor_[slot].r;
            g = slotColor_[slot].g;
            b = slotColor_[slot].b;
        } else {
            const float tr = prim.isSkin ? 1.0f : tint_.x;
            const float tg = prim.isSkin ? 1.0f : tint_.y;
            const float tb = prim.isSkin ? 1.0f : tint_.z;
            r *= tr; g *= tg; b *= tb;
            if (bluePalette_ && !prim.isSkin) {
                if (ContainsNoCase(prim.materialName, "Character_Main")) {
                    r = 0.18f; g = 0.34f; b = 0.72f;
                } else if (ContainsNoCase(prim.materialName, "Pants")) {
                    r = 0.09f; g = 0.14f; b = 0.26f;
                } else if (ContainsNoCase(prim.materialName, "Red")) {
                    r = 0.18f; g = 0.42f; b = 0.85f;
                }
            }
        }
    }

    // Fixed-function specular is interpolated per vertex.
    const float gloss = 1.0f - prim.roughness;
    const float strength = (.035f + .40f * prim.metallic) * gloss * gloss;
    const GLfloat specular[] = {strength, strength, strength, 1.0f};
    glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, specular);
    glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, gloss * 128.0f);
    glColor4f(r, g, b, prim.color.w * alpha);
}

void Menu3DModel::SetSlotColor(Slot slot, float r, float g, float b) {
    const int idx = static_cast<int>(slot);
    if (idx < 0 || idx >= static_cast<int>(Slot::Count)) return;
    slotColor_[idx] = SlotColor{ r, g, b, true };
}

void Menu3DModel::ClearSlotColors() {
    for (auto& c : slotColor_) c.set = false;
}

void Menu3DModel::SetSolidColor(float r, float g, float b) {
    solidColorSet_ = true;
    solidColor_ = Vec4{ r, g, b, 1.0f };
}

void Menu3DModel::ClearSolidColor() {
    solidColorSet_ = false;
}

int Menu3DModel::FindNode(const std::string& name) const {
    if (name.empty()) return -1;
    for (size_t i = 0; i < nodes_.size(); ++i) {
        if (nodes_[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

void Menu3DModel::SetNodeVisible(const std::string& name, bool visible) {
    const int i = FindNode(name);
    if (i >= 0) {
        Node& node = nodes_[static_cast<size_t>(i)];
        const bool turnedOn = (!node.visible && visible);
        node.visible = visible;
        node.rigidCacheValid = false;
        horizontalRadiusDirty_ = true;
        if (turnedOn && ready_) {
            SkinPrimitives();
        }
    }
}

float Menu3DModel::HorizontalRadius() const {
    if (!horizontalRadiusDirty_) return horizontalRadius_;
    float squared = 0.0f;
    for (const Node& node : nodes_) {
        if (!node.visible || node.mesh < 0 || node.mesh >= static_cast<int>(meshes_.size())) continue;
        for (const Primitive& primitive : meshes_[node.mesh].primitives) {
            for (const Vec3& point : primitive.skinnedPos) {
                squared = std::max(squared, point.x * point.x + point.z * point.z);
            }
        }
    }
    horizontalRadius_ = std::sqrt(squared);
    horizontalRadiusDirty_ = false;
    return horizontalRadius_;
}

bool Menu3DModel::GetNodeVisible(const std::string& name) const {
    const int i = FindNode(name);
    return (i >= 0) ? nodes_[static_cast<size_t>(i)].visible : false;
}

void Menu3DModel::SetNodeColorExcluded(const std::string& name, bool excluded) {
    const int i = FindNode(name);
    if (i >= 0) nodes_[static_cast<size_t>(i)].colorExcluded = excluded;
}

bool Menu3DModel::GetNodeWorldMatrix(const std::string& name, float out[16]) const {
    const int i = FindNode(name);
    if (i < 0 || !out) return false;
    std::memcpy(out, nodes_[static_cast<size_t>(i)].world.m, sizeof(float) * 16);
    return true;
}

bool Menu3DModel::DrawAttached(const Menu3DModel& accessory,
                               float px, float py, float pz,
                               float scale, float yOffset, float yawDegrees,
                               float socketYaw, float accessoryScale,
                               float opacity) const {
    if (!ready_ || !accessory.IsReady() || opacity <= 0.001f) return false;

    glPushMatrix();
    // 与 Draw() 完全一致的外层变换
    glTranslatef(0.0f, yOffset - minY_ * scale, 0.0f);
    glRotatef(yawDegrees, 0.0f, 1.0f, 0.0f);
    glScalef(scale, scale, scale);
    // 模型空间锚点（与蒙皮顶点同一空间）
    glTranslatef(px, py, pz);
    glRotatef(socketYaw, 0.0f, 1.0f, 0.0f);
    glScalef(accessoryScale, accessoryScale, accessoryScale);
    accessory.DrawRaw(opacity);
    glPopMatrix();
    return true;
}

void Menu3DModel::DrawHighlight(float scale, float yOffset, float yawDegrees) const {
    if (!ready_) return;
    glPushMatrix();
    constexpr float outlineScale = 1.012f;
    glTranslatef(0.0f, yOffset - minY_ * scale * outlineScale, 0.0f);
    glRotatef(yawDegrees, 0.0f, 1.0f, 0.0f);
    glScalef(scale * outlineScale, scale * outlineScale, scale * outlineScale);

    glDisable(GL_LIGHTING);
    glDepthMask(GL_FALSE);
    glEnable(GL_CULL_FACE);
    glCullFace(GL_FRONT);
    glColor4f(0.55f, 0.86f, 1.0f, 0.72f);

    glPushClientAttrib(GL_CLIENT_VERTEX_ARRAY_BIT);
    glEnableClientState(GL_VERTEX_ARRAY);
    for (const Node& node : nodes_) {
        if (!node.visible) continue;
        if (node.mesh < 0 || node.mesh >= static_cast<int>(meshes_.size())) continue;
        const Mesh& mesh = meshes_[node.mesh];
        for (const Primitive& prim : mesh.primitives) {
            if (prim.indices.empty() || prim.skinnedPos.empty()) continue;
            glVertexPointer(3, GL_FLOAT, sizeof(Vec3), prim.skinnedPos.data());
            glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(prim.indices.size()),
                           GL_UNSIGNED_INT, prim.indices.data());
        }
    }
    glPopClientAttrib();

    glCullFace(GL_BACK);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_TRUE);
    glEnable(GL_LIGHTING);
    glPopMatrix();
}
