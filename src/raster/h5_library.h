#pragma once

// What every HDF5 file this library writes shares: the one lock over the
// library, its setting up, a handle that closes itself, and h5py's words
// for an error HDF5 reported. The export (h5_writer) and the Find Objects
// training set (training_set) both work through these.
//
// HDF5 is built here without its thread safety (vcpkg cannot make it so
// for a static Windows build): every call into it is made under Lock, one
// lock for the whole library, so two threads may each hold a file at once.

#include <mutex>
#include <string>

#include <hdf5.h>

namespace geolabeller::raster::h5 {

// Held while HDF5 is called. Made the first time, it also sets the library
// up once: no error stacks printed to the console (each failure is turned
// into a message instead), and h5py's LZF filter registered, so "lzf" is
// written and read as h5py does.
class Lock {
public:
    Lock();

private:
    std::lock_guard<std::recursive_mutex> guard_;
};

// An HDF5 identifier, closed with its own function when it goes.
class Id {
public:
    using Closer = herr_t (*)(hid_t);
    Id() = default;
    Id(hid_t id, Closer closer) : id_(id), closer_(closer) {}
    ~Id() { reset(); }
    Id(Id&& other) noexcept : id_(other.id_), closer_(other.closer_) {
        other.id_ = H5I_INVALID_HID;
    }
    Id& operator=(Id&& other) noexcept {
        if (this != &other) {
            reset();
            id_ = other.id_;
            closer_ = other.closer_;
            other.id_ = H5I_INVALID_HID;
        }
        return *this;
    }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;

    void reset() {
        if (id_ >= 0 && closer_ != nullptr) closer_(id_);
        id_ = H5I_INVALID_HID;
    }
    hid_t get() const { return id_; }
    explicit operator bool() const { return id_ >= 0; }

private:
    hid_t id_ = H5I_INVALID_HID;
    Closer closer_ = nullptr;
};

// The message h5py raises for the error HDF5 just reported: the API
// call's description, capitalised as Python's str.capitalize() does, and
// the innermost cause in brackets ("Unable to synchronously open file
// (file signature not found)"), "[Errno n] " before it when the system
// gave the error a number. ``fallback`` when HDF5 reported nothing. The
// error stack is cleared.
std::string error_message(const std::string& fallback);

}  // namespace geolabeller::raster::h5
