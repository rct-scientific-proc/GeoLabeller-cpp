#include "raster/optimize_export.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <system_error>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <cpl_string.h>
#include <gdal_priv.h>

#include "core/paths.h"
#include "core/python_lower.h"
#include "raster/open_dataset.h"
#include "raster/optimize_export_tables.h"
#include "raster/python_paths.h"
#include "raster/rasterio_like.h"

namespace geolabeller::raster {

namespace {

using pypath::as_native;
using pypath::as_posix;
using pypath::join_paths;
using pypath::make_folders;
using pypath::os_error_text;
using pypath::parse_path;
using pypath::Parsed;
using pypath::python_repr;
using pypath::split_ext;

// -- text as Python reads it -------------------------------------------------

// One code point of UTF-8 text, and where it sits. A byte that is not
// UTF-8 is a unit of its own, passed on as it is.
struct Unit {
    char32_t code = 0;
    size_t begin = 0;
    size_t size = 1;
    bool valid = false;
};

std::vector<Unit> units_of(std::string_view text) {
    std::vector<Unit> units;
    size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        Unit unit;
        unit.begin = i;
        size_t size = 1;
        char32_t code = lead;
        if (lead < 0x80) {
            unit.valid = true;
        } else if (lead >= 0xC2 && lead <= 0xDF) {
            size = 2;
            code = lead & 0x1F;
        } else if (lead >= 0xE0 && lead <= 0xEF) {
            size = 3;
            code = lead & 0x0F;
        } else if (lead >= 0xF0 && lead <= 0xF4) {
            size = 4;
            code = lead & 0x07;
        }
        if (size > 1 && i + size <= text.size()) {
            bool whole = true;
            for (size_t k = 1; k < size; ++k) {
                const auto next = static_cast<unsigned char>(text[i + k]);
                if ((next & 0xC0) != 0x80) {
                    whole = false;
                    break;
                }
                code = (code << 6) | (next & 0x3F);
            }
            if (whole) {
                unit.valid = true;
                unit.size = size;
            }
        }
        unit.code = unit.valid ? code : lead;
        units.push_back(unit);
        i += unit.size;
    }
    return units;
}

void append_utf8(std::string& out, char32_t code) {
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
}

// str.isspace() of one code point: what strip() takes off and the
// pattern \s matches.
bool is_space(const Unit& unit) {
    if (!unit.valid) return false;
    const char32_t c = unit.code;
    return (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x20) ||
           c == 0x85 || c == 0xA0 || c == 0x1680 ||
           (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 ||
           c == 0x202F || c == 0x205F || c == 0x3000;
}

// str.strip()
std::string stripped(std::string_view text) {
    const std::vector<Unit> units = units_of(text);
    size_t first = 0;
    size_t last = units.size();
    while (first < last && is_space(units[first])) ++first;
    while (last > first && is_space(units[last - 1])) --last;
    if (first == last) return {};
    const size_t begin = units[first].begin;
    const size_t end = units[last - 1].begin + units[last - 1].size;
    return std::string(text.substr(begin, end - begin));
}

// str.casefold(): the lower case of each code point, but for those whose
// folded form is something else.
std::string casefold(std::string_view text) {
    std::string out;
    for (const Unit& unit : units_of(text)) {
        const std::string_view bytes = text.substr(unit.begin, unit.size);
        if (!unit.valid) {
            out += bytes;
            continue;
        }
        bool folded = false;
        for (const tables::FoldFull& full : tables::kFoldFull) {
            if (full.from != unit.code) continue;
            for (const char32_t to : full.to) {
                if (to != 0) append_utf8(out, to);
            }
            folded = true;
            break;
        }
        for (const tables::FoldRun& run : tables::kFoldRuns) {
            if (folded || unit.code < run.first || unit.code > run.last) {
                continue;
            }
            append_utf8(out, static_cast<char32_t>(
                                 static_cast<std::int64_t>(unit.code) +
                                 run.move));
            folded = true;
        }
        if (!folded) out += python_lower(bytes);
    }
    return out;
}

// The value of a decimal digit of any script, or -1.
int digit_value(char32_t code) {
    for (const char32_t zero : tables::kDecimalZeros) {
        if (code >= zero && code <= zero + 9) {
            return static_cast<int>(code - zero);
        }
    }
    return -1;
}

enum class IntRead { NotANumber, Whole, TooLarge };

// int(token): a sign, then digits, single underscores between them.
IntRead python_int(const std::vector<Unit>& token, std::int64_t& value) {
    size_t i = 0;
    bool negative = false;
    if (!token.empty() && (token[0].code == '+' || token[0].code == '-') &&
        token[0].valid) {
        negative = token[0].code == '-';
        i = 1;
    }
    const std::uint64_t limit =
        static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    std::uint64_t magnitude = 0;
    bool too_large = false;
    bool after_digit = false;
    for (; i < token.size(); ++i) {
        if (!token[i].valid) return IntRead::NotANumber;
        if (token[i].code == '_') {
            if (!after_digit) return IntRead::NotANumber;
            after_digit = false;
            continue;
        }
        const int digit = digit_value(token[i].code);
        if (digit < 0) return IntRead::NotANumber;
        if (magnitude > (limit - static_cast<std::uint64_t>(digit)) / 10) {
            too_large = true;
        } else {
            magnitude = magnitude * 10 + static_cast<std::uint64_t>(digit);
        }
        after_digit = true;
    }
    if (!after_digit) return IntRead::NotANumber;
    if (too_large) return IntRead::TooLarge;
    value = negative ? -static_cast<std::int64_t>(magnitude)
                     : static_cast<std::int64_t>(magnitude);
    return IntRead::Whole;
}

std::string ascii_upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

std::string ascii_lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

// Path(output_dir) / part / part / (stem + ".tif"), not yet as text.
Parsed plan(const std::string& output_dir, const std::string& group_path,
            const std::string& file_path) {
    std::vector<std::string> parts;
    size_t begin = 0;
    while (begin <= group_path.size()) {
        size_t end = group_path.find('/', begin);
        if (end == std::string::npos) end = group_path.size();
        if (end > begin) {
            parts.push_back(
                sanitize_path_part(group_path.substr(begin, end - begin)));
        }
        begin = end + 1;
    }
    const std::string stem = split_ext(parse_path(file_path).name()).first;
    parts.push_back(sanitize_path_part(stem) + ".tif");
    return join_paths(output_dir, parts);
}

Parsed with_name(Parsed path, const std::string& name) {
    if (!path.tail.empty()) path.tail.back() = name;
    return path;
}

// -- the conversion ----------------------------------------------------------

const char* gdal_resampling(OverviewResampling resampling) {
    switch (resampling) {
        case OverviewResampling::Average: return "AVERAGE";
        case OverviewResampling::Nearest: return "NEAREST";
        case OverviewResampling::Gauss: return "GAUSS";
        case OverviewResampling::Cubic: return "CUBIC";
        case OverviewResampling::Mode: return "MODE";
    }
    return "AVERAGE";
}

std::string structure_item(GDALDataset& dataset, const char* name) {
    const char* value = dataset.GetMetadataItem(name, "IMAGE_STRUCTURE");
    return value != nullptr ? std::string(value) : std::string();
}

// The "compress" rasterio's profile of the source carries: the last word
// of the file's COMPRESSION ("YCbCr JPEG" is JPEG), in small letters when
// it is one rasterio knows. Empty for an uncompressed file.
std::string source_compress(GDALDataset& source) {
    std::string value = structure_item(source, "COMPRESSION");
    while (!value.empty() &&
           std::isspace(static_cast<unsigned char>(value.back()))) {
        value.pop_back();
    }
    size_t begin = value.size();
    while (begin > 0 &&
           !std::isspace(static_cast<unsigned char>(value[begin - 1]))) {
        --begin;
    }
    value = value.substr(begin);
    constexpr const char* kKnown[] = {
        "JPEG",      "LZW",  "PACKBITS", "DEFLATE", "CCITTRLE",
        "CCITTFAX3", "CCITTFAX4", "LZMA", "NONE",   "ZSTD",
        "LERC",      "LERC_DEFLATE", "LERC_ZSTD", "WEBP", "JPEG2000"};
    for (const char* known : kKnown) {
        if (value == known) return ascii_lower(value);
    }
    return value;
}

// The file's INTERLEAVE and SOURCE_COLOR_SPACE by rasterio's names for
// them. False, with what Python says, for a value rasterio has no name
// for.
bool source_interleave(GDALDataset& source, std::string& name,
                       std::string& error) {
    const std::string value = structure_item(source, "INTERLEAVE");
    name.clear();
    if (value.empty()) return true;
    if (value == "PIXEL" || value == "LINE" || value == "BAND" ||
        value == "TILE") {
        name = ascii_lower(value);
        return true;
    }
    error = python_repr(value) + " is not a valid Interleaving";
    return false;
}

bool source_photometric(GDALDataset& source, std::string& name,
                        std::string& error) {
    const std::string value = structure_item(source, "SOURCE_COLOR_SPACE");
    name.clear();
    if (value.empty()) return true;
    constexpr const char* kNames[][2] = {
        {"MINISBLACK", "black"}, {"MINISWHITE", "white"}, {"RGB", "rgb"},
        {"CMYK", "cmyk"},        {"YCbCr", "ycbcr"},      {"CIELAB", "cielab"},
        {"ICCLAB", "icclab"},    {"ITULAB", "itulab"}};
    for (const auto& known : kNames) {
        if (value == known[0]) {
            name = known[1];
            return true;
        }
    }
    error = python_repr(value) + " is not a valid PhotometricInterp";
    return false;
}

// rasterio's update_tags(): the object's own tags with these set in them.
bool update_tags(GDALMajorObject& target, CSLConstList tags,
                 const char* domain, std::string& error) {
    CPLStringList merged(CSLDuplicate(target.GetMetadata(domain)));
    for (int i = 0; tags != nullptr && tags[i] != nullptr; ++i) {
        const std::string_view item(tags[i]);
        const size_t equals = item.find('=');
        if (equals == std::string_view::npos) continue;
        merged.SetNameValue(std::string(item.substr(0, equals)).c_str(),
                            std::string(item.substr(equals + 1)).c_str());
    }
    if (target.SetMetadata(merged.List(), domain) == CE_Failure) {
        error = "Tag update failed.";
        return false;
    }
    return true;
}

bool has_tags(CSLConstList tags) {
    for (int i = 0; tags != nullptr && tags[i] != nullptr; ++i) {
        if (std::string_view(tags[i]).find('=') != std::string_view::npos) {
            return true;
        }
    }
    return false;
}

enum class Copy { Written, Cancelled, Failed };

// The copy itself, into the file ``temp``: created, filled block by
// block, given everything the source carries, and closed.
Copy write_copy(GDALDataset& source, const std::string& temp,
                const OptimizeOptions& options,
                const std::function<bool()>& cancel_check,
                std::string& error) {
    const int width = source.GetRasterXSize();
    const int height = source.GetRasterYSize();
    const int count = source.GetRasterCount();
    GDALRasterBand* first = source.GetRasterBand(1);
    // rasterio names the type as numpy does, and numpy has one complex
    // type of 32-bit parts.
    GDALDataType type = first->GetRasterDataType();
    if (type == GDT_CInt32 || type == GDT_CFloat16) type = GDT_CFloat32;

    std::string interleave;
    std::string photometric;
    if (!source_interleave(source, interleave, error) ||
        !source_photometric(source, photometric, error)) {
        return Copy::Failed;
    }
    std::string compress = source_compress(source);
    int predictor = 0;
    const std::string asked =
        ascii_upper(options.compress.empty() ? "KEEP" : options.compress);
    if (asked == "NONE") {
        compress = "none";
    } else if (asked != "KEEP") {
        compress = ascii_lower(asked);
        if (asked == "DEFLATE" || asked == "LZW" || asked == "ZSTD") {
            // 3 for floating point, 2 for whole numbers.
            predictor = is_float_type(type) ? 3 : 2;
        }
    }
    // A JPEG source is YCbCr, which no other compression can be.
    if (ascii_lower(compress) != "jpeg" &&
        ascii_upper(photometric) == "YCBCR") {
        photometric.clear();
    }

    bool paletted = false;
    for (int b = 1; b <= count && !paletted; ++b) {
        const GDALColorTable* table = source.GetRasterBand(b)->GetColorTable();
        paletted = table != nullptr && table->GetColorEntryCount() > 0;
    }
    const OverviewResampling resampling =
        paletted ? OverviewResampling::Nearest : options.resampling;

    // A mask band - inside the file or a .msk beside it - is what says
    // which pixels are data. Alpha is a band and no-data a tag, so both
    // come across anyway; a mask worked out from no-data values is not a
    // band to write.
    const int flags = first->GetMaskFlags();
    const bool masked = (flags & GMF_PER_DATASET) != 0 &&
                        (flags & GMF_ALPHA) == 0 && (flags & GMF_NODATA) == 0;

    CPLStringList create;
    create.SetNameValue("TILED", "TRUE");
    const std::string block = std::to_string(options.blocksize);
    create.SetNameValue("BLOCKXSIZE", block.c_str());
    create.SetNameValue("BLOCKYSIZE", block.c_str());
    create.SetNameValue("BIGTIFF", "IF_SAFER");
    if (!compress.empty()) create.SetNameValue("COMPRESS", compress.c_str());
    if (predictor != 0) {
        create.SetNameValue("PREDICTOR", std::to_string(predictor).c_str());
    }
    if (!interleave.empty()) {
        create.SetNameValue("INTERLEAVE", interleave.c_str());
    }
    if (!photometric.empty()) {
        create.SetNameValue("PHOTOMETRIC", photometric.c_str());
    }

    // The mask goes inside the copy, and its overviews with it: beside
    // it, it would be a .tmp.msk the rename leaves behind.
    const ScopedConfig internal_mask("GDAL_TIFF_INTERNAL_MASK", "ON");
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    if (driver == nullptr) {
        error = "No such driver registered: GTiff";
        return Copy::Failed;
    }
    CPLErrorReset();
    GDALDatasetUniquePtr copy(driver->Create(temp.c_str(), width, height,
                                             count, type, create.List()));
    if (!copy) {
        error = rasterio_message(last_error("The copy could not be created"));
        return Copy::Failed;
    }
    std::string message;
    if (const std::optional<double> nodata = rasterio_nodata(first)) {
        for (int b = 1; b <= count; ++b) {
            if (gdal_failed(copy->GetRasterBand(b)->SetNoDataValue(*nodata),
                            message)) {
                error = message;
                return Copy::Failed;
            }
        }
    }
    double transform[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    source.GetGeoTransform(transform);
    if (copy->SetGeoTransform(transform) != CE_None) {
        error = "transform not set";
        return Copy::Failed;
    }
    CPLErrorReset();
    const std::string wkt = rasterio_crs_wkt(source);
    if (!wkt.empty() &&
        gdal_failed(copy->SetProjection(wkt.c_str()), message)) {
        error = message;
        return Copy::Failed;
    }

    // Block by block, so a huge image is never whole in memory.
    int block_width = 0;
    int block_height = 0;
    first->GetBlockSize(&block_width, &block_height);
    const size_t type_size =
        static_cast<size_t>(GDALGetDataTypeSizeBytes(type));
    std::vector<GByte> pixels;
    std::vector<GByte> mask;
    for (int row = 0; row < height; row += block_height) {
        const int rows = std::min(block_height, height - row);
        for (int column = 0; column < width; column += block_width) {
            const int columns = std::min(block_width, width - column);
            if (cancel_check && cancel_check()) return Copy::Cancelled;
            for (int b = 2; b <= count; ++b) {
                if (source.GetRasterBand(b)->GetRasterDataType() !=
                    first->GetRasterDataType()) {
                    error = "more than one 'dtype' found";
                    return Copy::Failed;
                }
            }
            pixels.resize(static_cast<size_t>(columns) * rows * count *
                          type_size);
            if (source.RasterIO(GF_Read, column, row, columns, rows,
                                pixels.data(), columns, rows, type, count,
                                nullptr, 0, 0, 0, nullptr) != CE_None) {
                error = "Read failed. See previous exception for details.";
                return Copy::Failed;
            }
            if (copy->RasterIO(GF_Write, column, row, columns, rows,
                               pixels.data(), columns, rows, type, count,
                               nullptr, 0, 0, 0, nullptr) != CE_None) {
                error = "Write failed. See previous exception for details.";
                return Copy::Failed;
            }
            if (!masked) continue;
            mask.resize(static_cast<size_t>(columns) * rows);
            if (first->GetMaskBand()->RasterIO(
                    GF_Read, column, row, columns, rows, mask.data(), columns,
                    rows, GDT_Byte, 0, 0) != CE_None) {
                error = "Read failed. See previous exception for details.";
                return Copy::Failed;
            }
            GDALRasterBand* target = copy->GetRasterBand(1);
            bool every = true;
            for (int b = 1; b <= count; ++b) {
                every = every && (copy->GetRasterBand(b)->GetMaskFlags() &
                                  GMF_PER_DATASET) != 0;
            }
            CPLErrorReset();
            if (!every &&
                gdal_failed(target->CreateMaskBand(GMF_PER_DATASET),
                            message)) {
                error = "Failed to create mask.";
                return Copy::Failed;
            }
            if (target->GetMaskBand()->RasterIO(
                    GF_Write, column, row, columns, rows, mask.data(),
                    columns, rows, GDT_Byte, 0, 0) != CE_None) {
                error = "Write failed. See previous exception for details.";
                return Copy::Failed;
            }
        }
    }

    // Everything else the source carries.
    CPLErrorReset();
    for (int b = 1; b <= count; ++b) {
        if (gdal_failed(copy->GetRasterBand(b)->SetColorInterpretation(
                            source.GetRasterBand(b)->GetColorInterpretation()),
                        message)) {
            error = message;
            return Copy::Failed;
        }
    }
    for (int b = 1; b <= count; ++b) {
        const GDALColorTable* table = source.GetRasterBand(b)->GetColorTable();
        if (table == nullptr || table->GetColorEntryCount() == 0) continue;
        GDALColorTable colours(GPI_RGB);
        for (int i = 0; i < table->GetColorEntryCount(); ++i) {
            colours.SetColorEntry(i, table->GetColorEntry(i));
        }
        GDALRasterBand* target = copy->GetRasterBand(b);
        target->SetColorInterpretation(GCI_PaletteIndex);
        target->SetColorTable(&colours);
        CPLErrorReset();
    }
    if (has_tags(source.GetMetadata()) &&
        !update_tags(*copy, source.GetMetadata(), nullptr, error)) {
        return Copy::Failed;
    }
    for (int b = 1; b <= count; ++b) {
        GDALRasterBand* band = source.GetRasterBand(b);
        if (has_tags(band->GetMetadata()) &&
            !update_tags(*copy->GetRasterBand(b), band->GetMetadata(), nullptr,
                         error)) {
            return Copy::Failed;
        }
    }
    bool described = false;
    bool with_units = false;
    for (int b = 1; b <= count; ++b) {
        GDALRasterBand* band = source.GetRasterBand(b);
        described = described || *band->GetDescription() != '\0';
        with_units = with_units || *band->GetUnitType() != '\0';
    }
    if (described) {
        for (int b = 1; b <= count; ++b) {
            copy->GetRasterBand(b)->SetDescription(
                source.GetRasterBand(b)->GetDescription());
        }
    }
    for (int b = 1; b <= count; ++b) {
        copy->GetRasterBand(b)->SetScale(source.GetRasterBand(b)->GetScale());
    }
    for (int b = 1; b <= count; ++b) {
        copy->GetRasterBand(b)->SetOffset(source.GetRasterBand(b)->GetOffset());
    }
    if (with_units) {
        for (int b = 1; b <= count; ++b) {
            copy->GetRasterBand(b)->SetUnitType(
                source.GetRasterBand(b)->GetUnitType());
        }
    }

    // Cancel is honoured between the stages too: pressed after the last
    // block, it is not followed by the overviews.
    if (cancel_check && cancel_check()) return Copy::Cancelled;

    // More than one level that comes out as a single pixel is refused, as
    // rasterio refuses it.
    int single_pixels = 0;
    std::vector<int> factors;
    for (const std::int64_t factor : options.overviews) {
        if (factor == 0) {
            error = "division by zero";
            return Copy::Failed;
        }
        const auto level = [factor](int extent) {
            return static_cast<std::int64_t>(
                static_cast<double>(extent + factor - 1) /
                static_cast<double>(factor));
        };
        if (level(height) == 1 && level(width) == 1) ++single_pixels;
    }
    if (single_pixels > 1) {
        error = "Too many overviews levels of 1x1 dimension were requested";
        return Copy::Failed;
    }
    for (const std::int64_t factor : options.overviews) {
        if (factor > INT_MAX || factor < INT_MIN) {
            error = "Python int too large to convert to C long";
            return Copy::Failed;
        }
        factors.push_back(static_cast<int>(factor));
    }
    if (!factors.empty()) {
        copy->FlushCache();
        CPLErrorReset();
        if (gdal_failed(copy->BuildOverviews(gdal_resampling(resampling),
                                             static_cast<int>(factors.size()),
                                             factors.data(), 0, nullptr,
                                             nullptr, nullptr),
                        message)) {
            error = message;
            return Copy::Failed;
        }
    }
    CPLStringList note;
    note.SetNameValue("resampling", resampling_name(resampling));
    if (!update_tags(*copy, note.List(), "rio_overview", error)) {
        return Copy::Failed;
    }
    copy.reset();
    CPLErrorReset();
    return Copy::Written;
}

void remove_quietly(const std::filesystem::path& file) {
    std::error_code ignored;
    std::filesystem::remove(file, ignored);
}

}  // namespace

// -- what the dialog offers --------------------------------------------------

const char* resampling_name(OverviewResampling resampling) {
    switch (resampling) {
        case OverviewResampling::Average: return "average";
        case OverviewResampling::Nearest: return "nearest";
        case OverviewResampling::Gauss: return "gauss";
        case OverviewResampling::Cubic: return "cubic";
        case OverviewResampling::Mode: return "mode";
    }
    return "average";
}

const std::vector<std::int64_t>& default_overviews() {
    static const std::vector<std::int64_t> levels = {2, 4, 8, 16, 32};
    return levels;
}

std::string default_overviews_text() {
    std::string text;
    for (const std::int64_t level : default_overviews()) {
        if (!text.empty()) text += ", ";
        text += std::to_string(level);
    }
    return text;
}

std::string optimize_structure_heading(size_t images) {
    return "Structure to be created (" + std::to_string(images) +
           " image(s)):";
}

std::string optimize_output_dir(std::string_view typed) {
    return stripped(typed);
}

std::vector<std::int64_t> parse_overviews(std::string_view text) {
    const std::string trimmed = stripped(text);
    const std::vector<Unit> units = units_of(trimmed);
    std::set<std::int64_t> factors;
    std::vector<Unit> token;
    const auto finish = [&factors, &token]() {
        std::int64_t value = 0;
        if (!token.empty() &&
            python_int(token, value) == IntRead::Whole && value > 1) {
            factors.insert(value);
        }
        token.clear();
    };
    for (const Unit& unit : units) {
        if (is_space(unit) || (unit.valid && unit.code == ',')) {
            finish();
        } else {
            token.push_back(unit);
        }
    }
    finish();
    if (factors.empty()) return default_overviews();
    return std::vector<std::int64_t>(factors.begin(), factors.end());
}

// -- where each copy goes ----------------------------------------------------

std::string sanitize_path_part(std::string_view part) {
    std::string safe(part);
    for (char& c : safe) {
        if (std::string_view("<>:\"/\\|?*").find(c) != std::string_view::npos) {
            c = '_';
        }
    }
    safe = stripped(safe);
    return safe.empty() ? std::string("_") : safe;
}

std::string plan_output_path(const std::string& output_dir,
                             const std::string& group_path,
                             const std::string& file_path) {
    return as_posix(plan(output_dir, group_path, file_path));
}

std::vector<std::string> plan_output_paths(
    const std::string& output_dir,
    const std::vector<std::pair<std::string, std::string>>& entries) {
    std::set<std::string> seen;
    std::vector<std::string> planned;
    for (const auto& [group_path, file_path] : entries) {
        Parsed path = plan(output_dir, group_path, file_path);
        if (seen.count(casefold(as_posix(path))) != 0) {
            const auto [stem, suffix] = split_ext(path.name());
            int n = 2;
            const auto numbered = [&]() {
                return with_name(path,
                                 stem + "_" + std::to_string(n) + suffix);
            };
            while (seen.count(casefold(as_posix(numbered()))) != 0) ++n;
            path = numbered();
        }
        std::string text = as_posix(path);
        seen.insert(casefold(text));
        planned.push_back(std::move(text));
    }
    return planned;
}

std::vector<PreviewNode> optimize_preview(
    const std::vector<OptimizeLayer>& layers) {
    // Built as a table of nodes and put together at the end: a node's
    // children are still being added to after it has a parent.
    struct Node {
        PreviewNode node;
        std::vector<size_t> children;
    };
    std::vector<Node> nodes;
    std::vector<size_t> top;
    std::map<std::string, size_t> groups;
    const auto attach = [&nodes, &top](size_t node, bool has_parent,
                                       size_t parent) {
        if (has_parent) {
            nodes[parent].children.push_back(node);
        } else {
            top.push_back(node);
        }
    };
    // The node of a group, made with the groups above it when new.
    // (false, 0) for the top itself.
    std::function<std::pair<bool, size_t>(const std::string&)> ensure_group =
        [&](const std::string& group_path) -> std::pair<bool, size_t> {
        if (group_path.empty()) return {false, 0};
        const auto found = groups.find(group_path);
        if (found != groups.end()) return {true, found->second};
        const size_t slash = group_path.rfind('/');
        const std::string parent_path =
            slash == std::string::npos ? std::string()
                                       : group_path.substr(0, slash);
        const std::string name = slash == std::string::npos
                                     ? group_path
                                     : group_path.substr(slash + 1);
        const std::pair<bool, size_t> parent =
            parent_path.empty() ? std::pair<bool, size_t>{false, 0}
                                : ensure_group(parent_path);
        Node item;
        item.node.text = name.empty() ? group_path : name;
        item.node.folder = true;
        nodes.push_back(std::move(item));
        const size_t index = nodes.size() - 1;
        attach(index, parent.first, parent.second);
        groups[group_path] = index;
        return {true, index};
    };

    // The planner the export uses, so the preview shows the name a
    // colliding file will really get.
    std::vector<std::pair<std::string, std::string>> entries;
    for (const OptimizeLayer& layer : layers) {
        entries.emplace_back(layer.group_path, layer.file_path);
    }
    const std::vector<std::string> planned = plan_output_paths("", entries);
    for (size_t i = 0; i < layers.size(); ++i) {
        const std::pair<bool, size_t> parent =
            ensure_group(layers[i].group_path);
        Node leaf;
        leaf.node.text = pypath::base_name(planned[i]);
        leaf.node.tooltip = layers[i].file_path;
        nodes.push_back(std::move(leaf));
        attach(nodes.size() - 1, parent.first, parent.second);
    }

    std::function<PreviewNode(size_t)> built = [&](size_t index) {
        PreviewNode node = nodes[index].node;
        for (const size_t child : nodes[index].children) {
            node.children.push_back(built(child));
        }
        return node;
    };
    std::vector<PreviewNode> out;
    for (const size_t index : top) out.push_back(built(index));
    return out;
}

std::vector<OptimizeTask> optimize_tasks(
    const std::vector<OptimizeLayer>& layers, const std::string& output_dir) {
    std::vector<std::pair<std::string, std::string>> entries;
    for (const OptimizeLayer& layer : layers) {
        entries.emplace_back(layer.group_path, layer.file_path);
    }
    const std::vector<std::string> planned =
        plan_output_paths(output_dir, entries);
    std::vector<OptimizeTask> tasks;
    for (size_t i = 0; i < layers.size(); ++i) {
        tasks.push_back({layers[i].file_path, planned[i]});
    }
    return tasks;
}

// -- the conversion ----------------------------------------------------------

OptimizeResult optimize_geotiff(const std::string& source,
                                const std::string& destination,
                                const OptimizeOptions& options,
                                const std::function<bool()>& cancel_check,
                                std::string* error) {
    std::string reason;
    const auto failed = [&reason, error]() {
        if (error != nullptr) *error = reason;
        return OptimizeResult::Failed;
    };
    // Both paths as Python's Path() writes them, which is how they are
    // handed to GDAL and so how they stand in what GDAL says of them.
    const std::string source_name = as_native(parse_path(source));
    const std::string target_name = as_native(parse_path(destination));
    const std::filesystem::path target = from_utf8(target_name);
    std::error_code ignored;
    if (std::filesystem::exists(target, ignored) && !options.overwrite) {
        return OptimizeResult::Skipped;
    }
    if (target.has_parent_path() &&
        !make_folders(target.parent_path(), reason)) {
        return failed();
    }

    GDALDatasetUniquePtr opened = open_as_rasterio(source_name, &reason);
    if (!opened) return failed();

    // Written under another name and renamed when whole, so a cancelled
    // or crashed run never leaves half a file in the copy's place.
    const std::string temp_name = target_name + ".tmp";
    const std::filesystem::path temp = from_utf8(temp_name);
    const Copy copy = write_copy(*opened, temp_name, options, cancel_check,
                                 reason);
    opened.reset();
    if (copy != Copy::Written) {
        remove_quietly(temp);
        return copy == Copy::Cancelled ? OptimizeResult::Cancelled : failed();
    }
    if (cancel_check && cancel_check()) {
        remove_quietly(temp);
        return OptimizeResult::Cancelled;
    }
    std::error_code failure;
    std::filesystem::rename(temp, target, failure);
    if (failure) {
        reason = os_error_text(failure, temp_name, target_name);
        return failed();
    }
    return OptimizeResult::Done;
}

OptimizeSummary optimize_all(
    const std::vector<OptimizeTask>& tasks, const OptimizeOptions& options,
    const std::function<void(int, int, const std::string&)>& progress,
    const std::function<bool()>& cancelled) {
    OptimizeSummary summary;
    const int total = static_cast<int>(tasks.size());
    // Once Cancel has been seen it stays seen, as the worker's flag does.
    const auto stop = [&summary, &cancelled]() {
        if (!summary.cancelled && cancelled && cancelled()) {
            summary.cancelled = true;
        }
        return summary.cancelled;
    };
    for (int i = 0; i < total; ++i) {
        if (stop()) break;
        const OptimizeTask& task = tasks[static_cast<size_t>(i)];
        if (progress) progress(i, total, pypath::base_name(task.source));
        std::string reason;
        switch (optimize_geotiff(task.source, task.destination, options, stop,
                                 &reason)) {
            case OptimizeResult::Done:
                ++summary.done;
                break;
            case OptimizeResult::Skipped:
                ++summary.skipped;
                break;
            case OptimizeResult::Failed:
                summary.errors.push_back({task.source, reason});
                break;
            case OptimizeResult::Cancelled:
                break;
        }
    }
    return summary;
}

// -- what is said about it ---------------------------------------------------

std::string optimize_progress_text(int index, int total,
                                   const std::string& filename) {
    return "Optimizing " + std::to_string(index + 1) + "/" +
           std::to_string(total) + ": " + filename;
}

std::string optimize_summary_text(const OptimizeSummary& summary) {
    std::string text =
        "Optimized " + std::to_string(summary.done) + " image(s).";
    if (summary.cancelled) text = "Export cancelled. " + text;
    if (summary.skipped != 0) {
        text += "\nSkipped " + std::to_string(summary.skipped) +
                " (output already existed).";
    }
    if (!summary.errors.empty()) {
        text += "\n\n" + std::to_string(summary.errors.size()) +
                " error(s):";
        const size_t shown = std::min<size_t>(summary.errors.size(), 5);
        for (size_t i = 0; i < shown; ++i) {
            text += "\n- " + pypath::base_name(summary.errors[i].source) +
                    ": " + summary.errors[i].reason;
        }
        if (summary.errors.size() > 5) {
            text += "\n... and " + std::to_string(summary.errors.size() - 5) +
                    " more.";
        }
    }
    return text;
}

bool optimize_summary_is_warning(const OptimizeSummary& summary) {
    return !summary.errors.empty();
}

std::string optimize_status_text(const OptimizeSummary& summary) {
    std::string text =
        "Optimized " + std::to_string(summary.done) + " image(s)";
    if (summary.skipped != 0) {
        text += ", " + std::to_string(summary.skipped) + " skipped";
    }
    return text;
}

}  // namespace geolabeller::raster
