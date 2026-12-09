#include "h5_describe.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <vector>

#include <hdf5.h>
#include <lzf_filter.h>

#include "core/sha256.h"

namespace geolabeller::testing {

namespace {

// Closes an HDF5 handle when it goes.
class Handle {
public:
    using Closer = herr_t (*)(hid_t);
    Handle(hid_t id, Closer closer) : id_(id), closer_(closer) {}
    ~Handle() {
        if (id_ >= 0) closer_(id_);
    }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    hid_t get() const { return id_; }
    bool ok() const { return id_ >= 0; }

private:
    hid_t id_;
    Closer closer_;
};

void quiet_library() {
    static const bool done = [] {
        H5open();
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
        register_lzf();
        return true;
    }();
    (void)done;
}

// A number as the oracle writes it: NaN and the infinities as text.
Json number(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
    return value;
}

std::string class_name(H5T_class_t type_class) {
    switch (type_class) {
        case H5T_INTEGER: return "integer";
        case H5T_FLOAT: return "float";
        case H5T_STRING: return "string";
        case H5T_ENUM: return "enum";
        case H5T_BITFIELD: return "bitfield";
        case H5T_OPAQUE: return "opaque";
        case H5T_COMPOUND: return "compound";
        case H5T_VLEN: return "vlen";
        case H5T_ARRAY: return "array";
        case H5T_REFERENCE: return "reference";
        default: return std::to_string(static_cast<int>(type_class));
    }
}

// A little-endian whole number of ``size`` bytes at ``bytes``.
std::int64_t integer_at(const unsigned char* bytes, size_t size,
                        bool is_signed) {
    std::uint64_t raw = 0;
    for (size_t i = 0; i < size && i < 8; ++i) {
        raw |= static_cast<std::uint64_t>(bytes[i]) << (8 * i);
    }
    if (is_signed && size < 8 && (raw >> (8 * size - 1)) & 1) {
        raw |= ~std::uint64_t{0} << (8 * size);
    }
    return static_cast<std::int64_t>(raw);
}

Json type_info(hid_t type) {
    Json out = Json::object();
    const H5T_class_t type_class = H5Tget_class(type);
    out["class"] = class_name(type_class);
    out["size"] = H5Tget_size(type);
    if (type_class == H5T_INTEGER || type_class == H5T_FLOAT ||
        type_class == H5T_BITFIELD) {
        out["order"] = H5Tget_order(type) == H5T_ORDER_LE ? "LE" : "BE";
        out["precision"] = H5Tget_precision(type);
        out["offset"] = H5Tget_offset(type);
        H5T_pad_t lsb = H5T_PAD_ZERO;
        H5T_pad_t msb = H5T_PAD_ZERO;
        H5Tget_pad(type, &lsb, &msb);
        out["pad"] = Json::array({static_cast<int>(lsb), static_cast<int>(msb)});
    }
    if (type_class == H5T_INTEGER) {
        out["signed"] = H5Tget_sign(type) == H5T_SGN_2;
    }
    if (type_class == H5T_FLOAT) {
        size_t spos = 0, epos = 0, esize = 0, mpos = 0, msize = 0;
        H5Tget_fields(type, &spos, &epos, &esize, &mpos, &msize);
        out["fields"] = Json::array({spos, epos, esize, mpos, msize});
        out["ebias"] = H5Tget_ebias(type);
        out["norm"] = static_cast<int>(H5Tget_norm(type));
        out["inpad"] = static_cast<int>(H5Tget_inpad(type));
    }
    if (type_class == H5T_STRING) {
        out["variable"] = H5Tis_variable_str(type) > 0;
        out["cset"] = H5Tget_cset(type) == H5T_CSET_UTF8 ? "utf-8" : "ascii";
        const H5T_str_t pad = H5Tget_strpad(type);
        out["strpad"] = pad == H5T_STR_NULLTERM  ? "nullterm"
                        : pad == H5T_STR_NULLPAD ? "nullpad"
                                                 : "spacepad";
    }
    if (type_class == H5T_ENUM) {
        Handle base(H5Tget_super(type), H5Tclose);
        out["base"] = type_info(base.get());
        const size_t size = H5Tget_size(base.get());
        const bool is_signed = H5Tget_sign(base.get()) == H5T_SGN_2;
        Json members = Json::array();
        const int count = H5Tget_nmembers(type);
        for (int i = 0; i < count; ++i) {
            char* name = H5Tget_member_name(type, static_cast<unsigned>(i));
            std::vector<unsigned char> raw(std::max<size_t>(size, 8), 0);
            H5Tget_member_value(type, static_cast<unsigned>(i), raw.data());
            members.push_back(Json::array(
                {std::string(name ? name : ""),
                 integer_at(raw.data(), size, is_signed)}));
            H5free_memory(name);
        }
        out["members"] = members;
    }
    return out;
}

std::vector<hsize_t> dims_of(hid_t space, std::vector<hsize_t>* most = nullptr) {
    const int rank = H5Sget_simple_extent_ndims(space);
    std::vector<hsize_t> dims(static_cast<size_t>(std::max(rank, 0)));
    std::vector<hsize_t> maxdims(dims.size());
    if (rank > 0) H5Sget_simple_extent_dims(space, dims.data(), maxdims.data());
    if (most != nullptr) *most = maxdims;
    return dims;
}

// Flat values put into the shape: nested lists, a lone value for no
// dimensions.
Json nested(const Json& flat, const std::vector<hsize_t>& dims, size_t level,
            size_t& at) {
    if (level == dims.size()) return flat[at++];
    Json out = Json::array();
    for (hsize_t i = 0; i < dims[level]; ++i) {
        out.push_back(nested(flat, dims, level + 1, at));
    }
    return out;
}

Json shaped(const Json& flat, const std::vector<hsize_t>& dims) {
    size_t at = 0;
    if (dims.empty()) return flat.empty() ? Json() : flat[0];
    return nested(flat, dims, 0, at);
}

// Every value of a dataset or attribute, flat. ``read`` reads into a
// buffer with the memory type given.
template <class Read>
Json flat_values(hid_t type, hssize_t count, const Read& read) {
    Json flat = Json::array();
    const H5T_class_t type_class = H5Tget_class(type);
    const auto n = static_cast<size_t>(std::max<hssize_t>(count, 0));
    if (type_class == H5T_STRING) {
        if (H5Tis_variable_str(type) > 0) {
            std::vector<char*> texts(n, nullptr);
            Handle memtype(H5Tcopy(type), H5Tclose);
            read(memtype.get(), texts.data());
            for (char* text : texts) flat.push_back(std::string(text ? text : ""));
            if (n) {
                hsize_t dims[1] = {n};
                Handle space(H5Screate_simple(1, dims, nullptr), H5Sclose);
                H5Treclaim(memtype.get(), space.get(), H5P_DEFAULT,
                           texts.data());
            }
        } else {
            const size_t size = H5Tget_size(type);
            std::vector<char> raw(n * size + 1, 0);
            Handle memtype(H5Tcopy(type), H5Tclose);
            read(memtype.get(), raw.data());
            for (size_t i = 0; i < n; ++i) {
                std::string text(raw.data() + i * size, size);
                while (!text.empty() && text.back() == '\0') text.pop_back();
                flat.push_back(text);
            }
        }
    } else if (type_class == H5T_INTEGER) {
        const bool is_unsigned_64 =
            H5Tget_sign(type) == H5T_SGN_NONE && H5Tget_size(type) == 8;
        if (is_unsigned_64) {
            std::vector<std::uint64_t> values(n);
            read(H5T_NATIVE_UINT64, values.data());
            for (const auto v : values) flat.push_back(v);
        } else {
            std::vector<std::int64_t> values(n);
            read(H5T_NATIVE_INT64, values.data());
            for (const auto v : values) flat.push_back(v);
        }
    } else if (type_class == H5T_FLOAT) {
        std::vector<double> values(n);
        read(H5T_NATIVE_DOUBLE, values.data());
        for (const double v : values) flat.push_back(number(v));
    } else if (type_class == H5T_ENUM) {
        Handle base(H5Tget_super(type), H5Tclose);
        const size_t size = H5Tget_size(type);
        const bool is_signed = H5Tget_sign(base.get()) == H5T_SGN_2;
        std::vector<unsigned char> raw(n * size + 1, 0);
        Handle memtype(H5Tcopy(type), H5Tclose);
        read(memtype.get(), raw.data());
        for (size_t i = 0; i < n; ++i) {
            flat.push_back(integer_at(raw.data() + i * size, size, is_signed));
        }
    } else {
        for (size_t i = 0; i < n; ++i) flat.push_back(nullptr);
    }
    return flat;
}

std::vector<std::string> attribute_names(hid_t object) {
    std::vector<std::string> names;
    H5Aiterate2(
        object, H5_INDEX_NAME, H5_ITER_INC, nullptr,
        [](hid_t, const char* name, const H5A_info_t*, void* data) -> herr_t {
            static_cast<std::vector<std::string>*>(data)->push_back(name);
            return 0;
        },
        &names);
    std::sort(names.begin(), names.end());
    return names;
}

// The attributes in the order the file lists them: as made when ``dcpl``
// tracks that order, else by name - in increasing order, as h5py iterates
// by default (the oracle's attribute_order). Not the native order: for
// attributes kept in the object header that is the header's, whatever
// the index.
Json attribute_order(hid_t object, hid_t dcpl) {
    unsigned order = 0;
    H5Pget_attr_creation_order(dcpl, &order);
    const H5_index_t index = (order & H5P_CRT_ORDER_TRACKED) != 0
                                 ? H5_INDEX_CRT_ORDER
                                 : H5_INDEX_NAME;
    std::vector<std::string> names;
    H5Aiterate2(
        object, index, H5_ITER_INC, nullptr,
        [](hid_t, const char* name, const H5A_info_t*, void* data) -> herr_t {
            static_cast<std::vector<std::string>*>(data)->push_back(name);
            return 0;
        },
        &names);
    Json out = Json::array();
    for (const std::string& name : names) out.push_back(name);
    return out;
}

Json attributes(hid_t object) {
    Json out = Json::object();
    for (const std::string& name : attribute_names(object)) {
        Handle attribute(H5Aopen(object, name.c_str(), H5P_DEFAULT),
                         H5Aclose);
        Handle type(H5Aget_type(attribute.get()), H5Tclose);
        Handle space(H5Aget_space(attribute.get()), H5Sclose);
        const std::vector<hsize_t> dims = dims_of(space.get());
        const hssize_t count = H5Sget_simple_extent_npoints(space.get());
        const Json flat =
            flat_values(type.get(), count, [&](hid_t memtype, void* buffer) {
                H5Aread(attribute.get(), memtype, buffer);
            });
        Json entry = Json::object();
        entry["type"] = type_info(type.get());
        Json shape = Json::array();
        for (const hsize_t d : dims) shape.push_back(d);
        entry["shape"] = shape;
        entry["value"] = shaped(flat, dims);
        out[name] = entry;
    }
    return out;
}

const char* layout_name(H5D_layout_t layout) {
    switch (layout) {
        case H5D_COMPACT: return "compact";
        case H5D_CONTIGUOUS: return "contiguous";
        case H5D_CHUNKED: return "chunked";
        default: return "other";
    }
}

Json dataset_info(hid_t file, const std::string& name) {
    Handle dataset(H5Dopen2(file, name.c_str(), H5P_DEFAULT), H5Dclose);
    Handle type(H5Dget_type(dataset.get()), H5Tclose);
    Handle space(H5Dget_space(dataset.get()), H5Sclose);
    Handle dcpl(H5Dget_create_plist(dataset.get()), H5Pclose);
    std::vector<hsize_t> most;
    const std::vector<hsize_t> dims = dims_of(space.get(), &most);
    const H5D_layout_t layout = H5Pget_layout(dcpl.get());

    Json info = Json::object();
    info["type"] = type_info(type.get());
    Json shape = Json::array();
    Json maxshape = Json::array();
    for (size_t i = 0; i < dims.size(); ++i) {
        shape.push_back(dims[i]);
        if (most[i] == H5S_UNLIMITED) {
            maxshape.push_back(-1);
        } else {
            maxshape.push_back(most[i]);
        }
    }
    info["shape"] = shape;
    info["maxshape"] = maxshape;
    info["layout"] = layout_name(layout);
    if (layout == H5D_CHUNKED) {
        std::vector<hsize_t> chunk(dims.size());
        H5Pget_chunk(dcpl.get(), static_cast<int>(chunk.size()), chunk.data());
        Json chunks = Json::array();
        for (const hsize_t c : chunk) chunks.push_back(c);
        info["chunks"] = chunks;
    } else {
        info["chunks"] = nullptr;
    }
    Json filters = Json::array();
    const int count = H5Pget_nfilters(dcpl.get());
    for (int i = 0; i < count; ++i) {
        unsigned flags = 0;
        size_t cd_count = 16;
        unsigned cd[16] = {};
        char filter_name[64] = {};
        unsigned config = 0;
        const H5Z_filter_t code =
            H5Pget_filter2(dcpl.get(), static_cast<unsigned>(i), &flags,
                           &cd_count, cd, sizeof filter_name, filter_name,
                           &config);
        Json values = Json::array();
        for (size_t v = 0; v < cd_count && v < 16; ++v) values.push_back(cd[v]);
        filters.push_back(Json::array({code, flags, values}));
    }
    info["filters"] = filters;
    H5D_fill_value_t defined = H5D_FILL_VALUE_UNDEFINED;
    H5Pfill_value_defined(dcpl.get(), &defined);
    info["fill_defined"] = defined == H5D_FILL_VALUE_USER_DEFINED ? "user"
                           : defined == H5D_FILL_VALUE_DEFAULT    ? "default"
                                                                  : "undefined";
    H5D_alloc_time_t alloc = H5D_ALLOC_TIME_DEFAULT;
    H5Pget_alloc_time(dcpl.get(), &alloc);
    info["alloc_time"] = alloc == H5D_ALLOC_TIME_EARLY  ? "early"
                         : alloc == H5D_ALLOC_TIME_LATE ? "late"
                         : alloc == H5D_ALLOC_TIME_INCR ? "incremental"
                                                        : "default";
    H5D_fill_time_t fill_time = H5D_FILL_TIME_IFSET;
    H5Pget_fill_time(dcpl.get(), &fill_time);
    info["fill_time"] = fill_time == H5D_FILL_TIME_ALLOC   ? "alloc"
                        : fill_time == H5D_FILL_TIME_NEVER ? "never"
                                                           : "ifset";
    // Whether the object header carries times. The creation property list
    // cannot say: HDF5 reports track_times on for every dataset it reopens,
    // so a header with times shows only in the object info.
    H5O_info2_t object{};
    H5Oget_info3(dataset.get(), &object, H5O_INFO_TIME);
    info["times"] = object.ctime != 0 || object.mtime != 0;
    unsigned order = 0;
    H5Pget_attr_creation_order(dcpl.get(), &order);
    info["attr_order"] = order;
    // An append that makes a column again keeps both orders (3.0.0).
    info["attr_names"] = attribute_order(dataset.get(), dcpl.get());
    info["attrs"] = attributes(dataset.get());

    const H5T_class_t type_class = H5Tget_class(type.get());
    if (defined == H5D_FILL_VALUE_USER_DEFINED &&
        (type_class == H5T_INTEGER || type_class == H5T_FLOAT ||
         type_class == H5T_ENUM)) {
        const Json fill = flat_values(type.get(), 1, [&](hid_t memtype,
                                                         void* buffer) {
            H5Pget_fill_value(dcpl.get(), memtype, buffer);
        });
        info["fill"] = fill[0];
    }

    const hssize_t points = H5Sget_simple_extent_npoints(space.get());
    const auto read = [&](hid_t memtype, void* buffer) {
        if (points > 0) {
            H5Dread(dataset.get(), memtype, H5S_ALL, H5S_ALL, H5P_DEFAULT,
                    buffer);
        }
    };
    if (type_class == H5T_STRING) {
        info["values"] = shaped(flat_values(type.get(), points, read), dims);
    } else if (name == "images" || name == "mask_pixels") {
        // The bytes as stored (every such dataset is little-endian).
        std::string bytes(static_cast<size_t>(std::max<hssize_t>(points, 0)) *
                              H5Tget_size(type.get()),
                          '\0');
        read(type.get(), bytes.data());
        info["digest"] = sha256_hex(bytes);
    } else {
        info["values"] = shaped(flat_values(type.get(), points, read), dims);
    }
    return info;
}

}  // namespace

Json h5_describe(const std::string& path) {
    quiet_library();
    Handle file(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose);
    if (!file.ok()) return nullptr;
    Json out = Json::object();
    H5F_info2_t file_info{};
    H5Fget_info2(file.get(), &file_info);
    out["superblock"] = file_info.super.version;
    out["attrs"] = attributes(file.get());
    std::vector<std::string> names;
    H5Literate2(
        file.get(), H5_INDEX_NAME, H5_ITER_INC, nullptr,
        [](hid_t, const char* name, const H5L_info2_t*, void* data) -> herr_t {
            static_cast<std::vector<std::string>*>(data)->push_back(name);
            return 0;
        },
        &names);
    std::sort(names.begin(), names.end());
    Json links = Json::object();
    Json datasets = Json::object();
    Json groups = Json::array();
    for (const std::string& name : names) {
        H5L_info2_t link{};
        H5Lget_info2(file.get(), name.c_str(), &link, H5P_DEFAULT);
        links[name] = Json{{"cset", link.cset == H5T_CSET_UTF8 ? "utf-8"
                                                               : "ascii"}};
        H5O_info2_t object{};
        H5Oget_info_by_name3(file.get(), name.c_str(), &object,
                             H5O_INFO_BASIC, H5P_DEFAULT);
        if (object.type == H5O_TYPE_DATASET) {
            datasets[name] = dataset_info(file.get(), name);
        } else {
            groups.push_back(name);
        }
    }
    out["links"] = links;
    out["datasets"] = datasets;
    out["groups"] = groups;
    return out;
}

}  // namespace geolabeller::testing
