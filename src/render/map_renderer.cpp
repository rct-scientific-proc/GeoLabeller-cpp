#include "render/map_renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_set>

#include <glad/glad.h>

#include "core/debug_log.h"

namespace geolabeller::render {

namespace {

using view::Layer;
using view::TileKey;

// A tile's points arrive as map units from the tile's own anchor; the
// anchor's place on the screen is worked out in doubles and handed over
// as ``u_offset`` (screen pixels from the middle of the view, y up).
const char* const kVertexShader = R"(#version 330 core
layout(location = 0) in vec2 a_place;
layout(location = 1) in vec2 a_uv;
uniform vec2 u_offset;
uniform float u_per_unit;
uniform vec2 u_half;
out vec2 v_uv;
void main() {
    vec2 pixels = a_place * u_per_unit + u_offset;
    gl_Position = vec4(pixels / u_half, 0.0, 1.0);
    v_uv = a_uv;
}
)";

// The tile holds colour with its alpha already multiplied in (no data is
// all zeros). The lookup tables work on plain colour.
const char* const kFragmentShader = R"(#version 330 core
uniform sampler2D u_tile;
uniform sampler2D u_lut;
uniform int u_use_lut;
in vec2 v_uv;
out vec4 colour;
float through(float value, int channel) {
    vec2 at = vec2((clamp(value, 0.0, 1.0) * 255.0 + 0.5) / 256.0, 0.5);
    return texture(u_lut, at)[channel];
}
void main() {
    vec4 c = texture(u_tile, v_uv);
    if (u_use_lut != 0 && c.a > 0.0) {
        vec3 plain = c.rgb / c.a;
        plain = vec3(through(plain.r, 0), through(plain.g, 1),
                     through(plain.b, 2));
        c = vec4(plain * c.a, c.a);
    }
    colour = c;
}
)";

GLuint compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024] = {};
        glGetShaderInfoLog(shader, sizeof log, nullptr, log);
        std::fprintf(stderr, "Shader failed to compile: %s\n", log);
    }
    return shader;
}

GLuint link(const char* vertex, const char* fragment) {
    const GLuint vs = compile(GL_VERTEX_SHADER, vertex);
    const GLuint fs = compile(GL_FRAGMENT_SHADER, fragment);
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok != GL_TRUE) {
        char log[1024] = {};
        glGetProgramInfoLog(program, sizeof log, nullptr, log);
        std::fprintf(stderr, "Shader failed to link: %s\n", log);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return program;
}

GLuint index_buffer(const std::vector<std::uint16_t>& indices) {
    GLuint buffer = 0;
    glGenBuffers(1, &buffer);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffer);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(indices.size() * sizeof(std::uint16_t)),
                 indices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    return buffer;
}

}  // namespace

MapRenderer::MapRenderer(raster::TileLoader& loader) : loader_(loader) {
    program_ = link(kVertexShader, kFragmentShader);
    u_offset_ = glGetUniformLocation(program_, "u_offset");
    u_per_unit_ = glGetUniformLocation(program_, "u_per_unit");
    u_half_ = glGetUniformLocation(program_, "u_half");
    u_tile_ = glGetUniformLocation(program_, "u_tile");
    u_lut_ = glGetUniformLocation(program_, "u_lut");
    u_use_lut_ = glGetUniformLocation(program_, "u_use_lut");
    const auto grid = view::mesh_indices(view::kMeshCells);
    grid_index_count_ = static_cast<int>(grid.size());
    grid_indices_ = index_buffer(grid);
    quad_indices_ = index_buffer(view::mesh_indices(1));
}

MapRenderer::~MapRenderer() {
    clear();
    for (auto& [table, texture] : luts_) glDeleteTextures(1, &texture);
    glDeleteBuffers(1, &grid_indices_);
    glDeleteBuffers(1, &quad_indices_);
    glDeleteProgram(program_);
}

void MapRenderer::release(Tile& tile) {
    if (tile.texture != 0) glDeleteTextures(1, &tile.texture);
    if (tile.vbo != 0) glDeleteBuffers(1, &tile.vbo);
    if (tile.vao != 0) glDeleteVertexArrays(1, &tile.vao);
    bytes_ -= std::min(bytes_, tile.bytes);
    tile = Tile{};
}

void MapRenderer::clear() {
    for (auto& [key, tile] : tiles_) release(tile);
    tiles_.clear();
    pending_.clear();
    by_request_.clear();
    bytes_ = 0;
    loader_.want({});
}

void MapRenderer::forget(view::LayerId id) {
    for (auto it = tiles_.begin(); it != tiles_.end();) {
        if (it->first.layer == id) {
            release(it->second);
            it = tiles_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->first.layer == id) {
            by_request_.erase(it->second.id);
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
}

MapRenderer::Tile* MapRenderer::find(const TileKey& key) {
    const auto found = tiles_.find(key);
    return found == tiles_.end() ? nullptr : &found->second;
}

const MapRenderer::Tile* MapRenderer::find(const TileKey& key) const {
    const auto found = tiles_.find(key);
    return found == tiles_.end() ? nullptr : &found->second;
}

bool MapRenderer::current(const Tile* tile, const Layer& layer) const {
    return tile != nullptr && tile->pixels_version == layer.pixels_version;
}

unsigned MapRenderer::lut_texture(const DisplaySettings& settings) {
    const auto tables = settings.lut();
    if (!tables) return 0;
    const auto found = luts_.find(*tables);
    if (found != luts_.end()) return found->second;
    // A few dozen at most are ever kept: one per set of sliders in use.
    if (luts_.size() > 64) {
        for (auto& [table, texture] : luts_) glDeleteTextures(1, &texture);
        luts_.clear();
    }
    std::vector<std::uint8_t> texels(256 * 3);
    for (int i = 0; i < 256; ++i) {
        for (int channel = 0; channel < 3; ++channel) {
            texels[static_cast<size_t>(i) * 3 + channel] =
                (*tables)[channel][i];
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 256, 1, 0, GL_RGB,
                 GL_UNSIGNED_BYTE, texels.data());
    luts_[*tables] = texture;
    return texture;
}

bool MapRenderer::collect(view::Scene& scene,
                          std::vector<view::LayerId>* framed,
                          std::vector<view::LayerId>* read,
                          std::vector<Failure>* failed) {
    bool any = false;
    // A share of what is waiting each frame: the window stays live while
    // a screenful of tiles lands.
    for (raster::TileResult& result : loader_.take_results(48)) {
        any = true;
        const auto request = by_request_.find(result.id);
        if (request == by_request_.end()) continue;
        const TileKey key = request->second;
        by_request_.erase(request);
        const auto waiting = pending_.find(key);
        if (waiting == pending_.end() || waiting->second.id != result.id) {
            continue;       // asked again since, for other pixels
        }
        const Pending pending = waiting->second;
        pending_.erase(waiting);
        Layer* layer = scene.get(key.layer);
        if (layer == nullptr ||
            layer->pixels_version != pending.pixels_version) {
            continue;
        }

        // Failed reads too: a file smaller than the project recorded it
        // is read past its edge, and that is how it is noticed.
        if (read != nullptr &&
            std::find(read->begin(), read->end(), layer->id) == read->end()) {
            read->push_back(layer->id);
        }

        Tile& tile = tiles_[key];
        if (tile.texture != 0) {
            glDeleteTextures(1, &tile.texture);
            tile.texture = 0;
        }
        bytes_ -= std::min(bytes_, tile.bytes);
        tile.bytes = 0;
        tile.holes.clear();
        tile.pixels_version = pending.pixels_version;
        tile.blank = result.result == raster::ReadResult::Empty;
        tile.failed = result.result == raster::ReadResult::Failed;
        if (tile.failed) {
            debug("Could not read " + layer->path + ": " + result.error);
            if (failed != nullptr) {
                failed->push_back(
                    Failure{layer->id, pending.pixels_version, result.error});
            }
        }
        tile.last_used = frame_;
        if (result.result == raster::ReadResult::Drawn &&
            result.pixels.width > 0 && result.pixels.height > 0) {
            const raster::Pixels& pixels = result.pixels;
            tile.width = pixels.width;
            tile.height = pixels.height;
            glGenTextures(1, &tile.texture);
            glBindTexture(GL_TEXTURE_2D, tile.texture);
            // Shrunk smoothly, enlarged as the pixels they are.
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S,
                            GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T,
                            GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixels.width,
                         pixels.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                         pixels.rgba.data());
            tile.bytes = pixels.rgba.size();
            bytes_ += tile.bytes;
            if (!pixels.all_data) {
                const size_t count =
                    static_cast<size_t>(pixels.width) * pixels.height;
                tile.holes.assign((count + 7) / 8, 0);
                for (size_t i = 0; i < count; ++i) {
                    if (pixels.rgba[i * 4 + 3] == 0) {
                        tile.holes[i / 8] |=
                            static_cast<std::uint8_t>(1u << (i % 8));
                    }
                }
            }
        }
        if (pending.fraction && !tile.failed) {
            if (result.fraction) {
                layer->data_fraction =
                    view::Fraction{result.fraction->left, result.fraction->top,
                                   result.fraction->right,
                                   result.fraction->bottom};
            } else {
                layer->data_fraction.reset();
            }
            layer->fraction_level = key.level;
            if (framed != nullptr) framed->push_back(layer->id);
        }
    }
    glBindTexture(GL_TEXTURE_2D, 0);
    evict();
    return any;
}

void MapRenderer::evict() {
    if (bytes_ <= budget_) return;
    std::vector<std::pair<std::uint64_t, TileKey>> idle;
    for (const auto& [key, tile] : tiles_) {
        if (tile.last_used < frame_) idle.emplace_back(tile.last_used, key);
    }
    std::sort(idle.begin(), idle.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [used, key] : idle) {
        if (bytes_ <= budget_) break;
        const auto found = tiles_.find(key);
        release(found->second);
        tiles_.erase(found);
    }
}

void MapRenderer::want(std::vector<Want>& wants, const Layer& layer,
                       const TileKey& key, const DisplaySettings& settings,
                       int kind, double distance) {
    const view::TileSpan span = view::tile_span(layer.width, layer.height,
                                                key.level, key.tx, key.ty);
    if (span.width <= 0 || span.height <= 0) return;
    Pending& pending = pending_[key];
    if (pending.id == 0 || pending.pixels_version != layer.pixels_version) {
        if (pending.id != 0) by_request_.erase(pending.id);
        pending.id = next_request_++;
        pending.pixels_version = layer.pixels_version;
        const bool whole = span.x == 0 && span.y == 0 &&
                           span.width == layer.width &&
                           span.height == layer.height;
        // The picture of the whole image says where its data is - the
        // finer the picture, the closer.
        pending.fraction = whole && key.level < layer.fraction_level;
        by_request_[pending.id] = key;
    }
    Want want;
    want.kind = kind;
    want.z = layer.z;
    want.distance = distance;
    want.request.id = pending.id;
    want.request.path = layer.path;
    want.request.window = {span.x, span.y, span.width, span.height};
    want.request.out_width = span.out_width;
    want.request.out_height = span.out_height;
    want.request.settings = settings;
    want.request.want_fraction = pending.fraction;
    wants.push_back(std::move(want));
}

bool MapRenderer::ready_mesh(Tile& tile, const Layer& layer,
                             const TileKey& key) {
    if (tile.vao != 0 && tile.placement_version == layer.placement_version) {
        return tile.index_count > 0;
    }
    const view::TileMesh mesh =
        view::tile_mesh(layer, key.level, key.tx, key.ty);
    tile.placement_version = layer.placement_version;
    if (tile.vao == 0) {
        glGenVertexArrays(1, &tile.vao);
        glGenBuffers(1, &tile.vbo);
    }
    if (mesh.empty()) {
        tile.index_count = 0;
        return false;
    }
    tile.anchor = mesh.anchor;
    tile.index_count = static_cast<int>(mesh.indices.size());
    tile.grid = tile.index_count == grid_index_count_;
    glBindVertexArray(tile.vao);
    glBindBuffer(GL_ARRAY_BUFFER, tile.vbo);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(mesh.vertices.size() * sizeof(float)),
                 mesh.vertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                          reinterpret_cast<const void*>(2 * sizeof(float)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER,
                 tile.grid ? grid_indices_ : quad_indices_);
    return true;
}

void MapRenderer::draw_tile(Tile& tile, const view::Camera& camera) {
    const view::Point centre = camera.centre();
    const double scale = camera.scale();
    glUniform2f(u_offset_,
                static_cast<float>((tile.anchor.x - centre.x) / scale),
                static_cast<float>((tile.anchor.y - centre.y) / scale));
    glBindTexture(GL_TEXTURE_2D, tile.texture);
    glBindVertexArray(tile.vao);
    glDrawElements(GL_TRIANGLES, tile.index_count, GL_UNSIGNED_SHORT, nullptr);
    tile.last_used = frame_;
    ++stats_.drawn;
}

void MapRenderer::draw(const view::Scene& scene, const view::Camera& camera,
                       const SettingsOf& settings_of, const Viewport& viewport,
                       const std::vector<view::LayerId>& warm,
                       const std::vector<view::LayerId>& held) {
    ++frame_;
    stats_.drawn = 0;
    view_missing_ = 0;
    std::vector<Want> wants;

    const GLint gl_y = viewport.window_height - (viewport.y + viewport.height);
    glViewport(viewport.x, gl_y, viewport.width, viewport.height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(viewport.x, gl_y, viewport.width, viewport.height);
    glClearColor(0.125f, 0.13f, 0.14f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(program_);
    glUniform1i(u_tile_, 0);
    glUniform1i(u_lut_, 1);
    glUniform1f(u_per_unit_, static_cast<float>(1.0 / camera.scale()));
    glUniform2f(u_half_, static_cast<float>(camera.width() / 2.0),
                static_cast<float>(camera.height() / 2.0));
    glActiveTexture(GL_TEXTURE0);

    struct Item {
        TileKey key;
        Tile* tile;
    };
    std::vector<Item> under;
    std::vector<Item> over;
    const view::Rect view = camera.bounds();
    for (const Layer* layer : scene.drawn()) {
        if (layer->width <= 0 || layer->height <= 0 || layer->bounds.empty() ||
            !layer->bounds.intersects(view)) {
            continue;
        }
        const DisplaySettings& settings = settings_of(*layer);
        const int levels = view::level_count(layer->width, layer->height);
        const int whole = view::whole_level(layer->width, layer->height);
        const int desired =
            view::level_for(camera.scale(), layer->native, levels);

        // The whole picture first: quick to read, it stands in for the
        // tiles still on their way and shows where the image's data is.
        if (desired < whole) {
            const TileKey key{layer->id, whole, 0, 0};
            if (!current(find(key), *layer)) {
                want(wants, *layer, key, settings, 0, 0.0);
            }
        }

        const view::TileRange range =
            view::tiles_in_view(*layer, view, desired);
        under.clear();
        over.clear();
        std::optional<view::Point> middle;
        if (range.count() > 1) {
            const view::Point at = view.centre();
            middle = layer->to_pixel(at.x, at.y);
        }
        const double side = static_cast<double>(view::kTileSize) *
                            static_cast<double>(1ll << desired);
        for (int ty = range.ty0; ty <= range.ty1; ++ty) {
            for (int tx = range.tx0; tx <= range.tx1; ++tx) {
                const TileKey key{layer->id, desired, tx, ty};
                Tile* tile = find(key);
                if (!current(tile, *layer)) {
                    const double distance =
                        middle ? std::hypot((tx + 0.5) - middle->x / side,
                                            (ty + 0.5) - middle->y / side)
                               : 0.0;
                    want(wants, *layer, key, settings, 1, distance);
                    ++view_missing_;
                    if (tile == nullptr || tile->texture == 0) {
                        // Nothing of its own to show yet: the nearest
                        // coarser picture of the same ground.
                        for (int level = desired + 1; level < levels;
                             ++level) {
                            const int shift = level - desired;
                            const TileKey above{layer->id, level,
                                                tx >> shift, ty >> shift};
                            Tile* coarse = find(above);
                            if (coarse == nullptr || coarse->texture == 0) {
                                continue;
                            }
                            const bool listed = std::any_of(
                                under.begin(), under.end(),
                                [&](const Item& item) {
                                    return item.key == above;
                                });
                            if (!listed) under.push_back({above, coarse});
                            break;
                        }
                    }
                }
                if (tile != nullptr && tile->texture != 0) {
                    over.push_back({key, tile});
                }
            }
        }
        if (under.empty() && over.empty()) continue;

        const unsigned lut = lut_texture(settings);
        glUniform1i(u_use_lut_, lut != 0 ? 1 : 0);
        if (lut != 0) {
            glActiveTexture(GL_TEXTURE1);
            glBindTexture(GL_TEXTURE_2D, lut);
            glActiveTexture(GL_TEXTURE0);
        }
        for (std::vector<Item>* items : {&under, &over}) {
            for (Item& item : *items) {
                if (ready_mesh(*item.tile, *layer, item.key)) {
                    draw_tile(*item.tile, camera);
                }
            }
        }
    }

    // What is wanted soon and not in view: the picture each is framed by,
    // and the tiles a view fitted to it will show.
    for (const view::LayerId id : warm) {
        const Layer* layer = scene.get(id);
        if (layer == nullptr || layer->width <= 0 || layer->height <= 0 ||
            layer->bounds.empty()) {
            continue;
        }
        const DisplaySettings& settings = settings_of(*layer);
        const int levels = view::level_count(layer->width, layer->height);
        const int whole = view::whole_level(layer->width, layer->height);
        const TileKey picture{layer->id, whole, 0, 0};
        if (Tile* tile = find(picture); current(tile, *layer)) {
            tile->last_used = frame_;
        } else {
            want(wants, *layer, picture, settings, 2, 0.0);
        }
        view::Camera fitted = camera;
        fitted.fit(layer->frame_bounds());
        const int desired =
            view::level_for(fitted.scale(), layer->native, levels);
        const view::TileRange range =
            view::tiles_in_view(*layer, fitted.bounds(), desired);
        if (range.count() > 64) continue;
        double order = 1.0;
        for (int ty = range.ty0; ty <= range.ty1; ++ty) {
            for (int tx = range.tx0; tx <= range.tx1; ++tx) {
                const TileKey key{layer->id, desired, tx, ty};
                if (Tile* tile = find(key); current(tile, *layer)) {
                    tile->last_used = frame_;
                } else {
                    want(wants, *layer, key, settings, 2, order);
                }
                order += 1.0;
            }
        }
    }

    // Kept in memory whatever the view shows: the picture of the whole of
    // each, asked for in the order given, after everything above.
    double held_order = 1e6;
    for (const view::LayerId id : held) {
        const Layer* layer = scene.get(id);
        if (layer == nullptr || layer->width <= 0 || layer->height <= 0 ||
            layer->missing) {
            continue;
        }
        const TileKey picture{
            layer->id, view::whole_level(layer->width, layer->height), 0, 0};
        if (Tile* tile = find(picture); current(tile, *layer)) {
            tile->last_used = frame_;
        } else {
            want(wants, *layer, picture, settings_of(*layer), 2, held_order);
        }
        held_order += 1.0;
    }

    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glDisable(GL_SCISSOR_TEST);

    // Most wanted first: whole pictures, then the view's tiles from the
    // top layer down and the middle of the view out, then the rest.
    std::stable_sort(wants.begin(), wants.end(),
                     [](const Want& a, const Want& b) {
                         if (a.kind != b.kind) return a.kind < b.kind;
                         if (a.kind == 2) return a.distance < b.distance;
                         if (a.z != b.z) return a.z > b.z;
                         return a.distance < b.distance;
                     });
    std::unordered_set<std::uint64_t> asked;
    std::vector<raster::TileRequest> requests;
    requests.reserve(wants.size());
    for (Want& item : wants) {
        if (!asked.insert(item.request.id).second) continue;
        requests.push_back(std::move(item.request));
    }
    stats_.wanted = requests.size();
    loader_.want(std::move(requests));
    // What is no longer asked for and was never started is forgotten.
    for (auto it = pending_.begin(); it != pending_.end();) {
        const std::uint64_t id = it->second.id;
        if (asked.count(id) == 0 && !loader_.in_hand(id)) {
            by_request_.erase(id);
            it = pending_.erase(it);
        } else {
            ++it;
        }
    }
    stats_.tiles = tiles_.size();
    stats_.bytes = bytes_;
}

std::optional<bool> MapRenderer::data_at(const Layer& layer, double px,
                                         double py) const {
    if (!layer.holds_pixel(px, py)) return false;
    const int levels = view::level_count(layer.width, layer.height);
    for (int level = 0; level < levels; ++level) {
        const TileKey key = view::tile_holding(layer, level, px, py);
        const Tile* tile = find(key);
        if (!current(tile, layer) || tile->failed) continue;
        if (tile->blank) return false;
        if (tile->texture == 0) continue;
        if (tile->holes.empty()) return true;
        const view::TileSpan span = view::tile_span(
            layer.width, layer.height, level, key.tx, key.ty);
        if (span.width <= 0 || span.height <= 0) continue;
        const int column = std::clamp(
            static_cast<int>((px - span.x) * tile->width / span.width), 0,
            tile->width - 1);
        const int row = std::clamp(
            static_cast<int>((py - span.y) * tile->height / span.height), 0,
            tile->height - 1);
        const size_t index = static_cast<size_t>(row) * tile->width + column;
        return (tile->holes[index / 8] & (1u << (index % 8))) == 0;
    }
    return std::nullopt;
}

bool MapRenderer::holds(view::LayerId id) const {
    for (const auto& [key, tile] : tiles_) {
        if (key.layer == id) return true;
    }
    return false;
}

bool MapRenderer::has_picture(const Layer& layer) const {
    const int levels = view::level_count(layer.width, layer.height);
    for (int level = view::whole_level(layer.width, layer.height);
         level < levels; ++level) {
        if (current(find(TileKey{layer.id, level, 0, 0}), layer)) return true;
    }
    return false;
}

bool MapRenderer::picture_failed(const Layer& layer) const {
    const int levels = view::level_count(layer.width, layer.height);
    for (int level = view::whole_level(layer.width, layer.height);
         level < levels; ++level) {
        const Tile* tile = find(TileKey{layer.id, level, 0, 0});
        if (current(tile, layer)) return tile->failed;
    }
    return false;
}

}  // namespace geolabeller::render
