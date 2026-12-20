#pragma once
// MSVC-compatible NVSDK_NGX_Parameter implementation for nvngx_dlssnr.dll
// (DLSS 5 / Neural Rendering, NGX feature 18).
// MSVC lays out overloaded virtual methods in reverse declaration order:
//   slots 0..7: Set(void*, ID3D12Resource*, ID3D11Resource*, int, unsigned int, double, float, unsigned long long)
//   slots 8..15: matching Get overloads
//   slot 16: Reset()
#include <bit>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mhw::neural {

enum class ParamKind : int { ull = 0, f, d, ui, i, d3d11, d3d12, ptr };
inline constexpr int kParamOk = 1;                         // NVSDK_NGX_Result_Success
inline constexpr int kParamMissing = static_cast<int>(0xBAD00005U); // NVSDK_NGX_Result_FAIL_InvalidParameter

struct NrParams {
    void **vtbl{}; // must be first (C++ vptr)
    struct Entry {
        std::string key;
        ParamKind kind{ParamKind::ull};
        std::uint64_t u{};
        double d{};
        void *p{};
        bool read{};
    };
    struct KeyHash {
        using is_transparent = void;
        std::size_t operator()(std::string_view k) const noexcept { return std::hash<std::string_view>{}(k); }
    };
    std::mutex mutex;
    std::vector<Entry> entries;
    std::unordered_map<std::string, std::size_t, KeyHash, std::equal_to<>> indices;

    NrParams() {
        entries.reserve(64);
        indices.reserve(64);
    }

    Entry *find_unlocked(const char *k) {
        const auto it = indices.find(std::string_view{k});
        return it == indices.end() ? nullptr : &entries[it->second];
    }

    template <class F> void put_unlocked(const char *k, ParamKind kind, F &&assign) {
        Entry *e = find_unlocked(k);
        if (!e) {
            entries.push_back(Entry{k, kind, 0, 0.0, nullptr, false});
            e = &entries.back();
            indices.emplace(e->key, entries.size() - 1);
        }
        Entry value{{}, kind, 0, 0.0, nullptr, false};
        assign(value);
        if (e->kind == value.kind && e->u == value.u &&
            std::bit_cast<std::uint64_t>(e->d) == std::bit_cast<std::uint64_t>(value.d) && e->p == value.p)
            return;
        e->kind = value.kind;
        e->u = value.u;
        e->d = value.d;
        e->p = value.p;
    }

    template <class F> void put(const char *k, ParamKind kind, F &&assign) {
        if (!k || !*k) return;
        std::scoped_lock lock{mutex};
        put_unlocked(k, kind, std::forward<F>(assign));
    }

    struct Batch {
        NrParams &owner;
        std::unique_lock<std::mutex> lock;
        explicit Batch(NrParams &p) : owner(p), lock(p.mutex) {}
        void set_ui(const char *k, unsigned v) {
            owner.put_unlocked(k, ParamKind::ui, [&](Entry &e) { e.u = v; });
        }
        void set_i(const char *k, int v) {
            owner.put_unlocked(k, ParamKind::i, [&](Entry &e) { e.u = static_cast<std::uint64_t>(static_cast<std::int64_t>(v)); });
        }
        void set_f(const char *k, float v) {
            owner.put_unlocked(k, ParamKind::f, [&](Entry &e) { e.d = v; });
        }
        void set_res(const char *k, void *v) {
            owner.put_unlocked(k, ParamKind::d3d12, [&](Entry &e) { e.p = v; });
        }
    };
    Batch batch() { return Batch(*this); }

    template <class F> int get(const char *k, F &&extract) {
        std::scoped_lock lock{mutex};
        Entry *e = k ? find_unlocked(k) : nullptr;
        if (!e) return kParamMissing;
        e->read = true;
        extract(*e);
        return kParamOk;
    }

    static double as_number(const Entry &e) noexcept {
        switch (e.kind) {
        case ParamKind::ull:
        case ParamKind::ui: return static_cast<double>(e.u);
        case ParamKind::i: return static_cast<double>(static_cast<std::int64_t>(e.u));
        case ParamKind::f:
        case ParamKind::d: return e.d;
        case ParamKind::d3d11:
        case ParamKind::d3d12:
        case ParamKind::ptr: return static_cast<double>(reinterpret_cast<std::uintptr_t>(e.p));
        }
        return 0.0;
    }

    void set_ui(const char *k, unsigned v) { put(k, ParamKind::ui, [&](Entry &e) { e.u = v; }); }
    void set_i(const char *k, int v) {
        put(k, ParamKind::i, [&](Entry &e) { e.u = static_cast<std::uint64_t>(static_cast<std::int64_t>(v)); });
    }
    void set_f(const char *k, float v) { put(k, ParamKind::f, [&](Entry &e) { e.d = v; }); }
    void set_res(const char *k, void *v) { put(k, ParamKind::d3d12, [&](Entry &e) { e.p = v; }); }
};

namespace detail {
inline NrParams *self(void *s) noexcept {
    return static_cast<NrParams *>(s);
}
inline void set_ull(void *s, const char *k, unsigned long long v) {
    self(s)->put(k, ParamKind::ull, [&](NrParams::Entry &e) { e.u = v; });
}
inline void set_f(void *s, const char *k, float v) {
    self(s)->put(k, ParamKind::f, [&](NrParams::Entry &e) { e.d = v; });
}
inline void set_d(void *s, const char *k, double v) {
    self(s)->put(k, ParamKind::d, [&](NrParams::Entry &e) { e.d = v; });
}
inline void set_ui(void *s, const char *k, unsigned v) {
    self(s)->put(k, ParamKind::ui, [&](NrParams::Entry &e) { e.u = v; });
}
inline void set_i(void *s, const char *k, int v) {
    self(s)->put(k, ParamKind::i, [&](NrParams::Entry &e) { e.u = static_cast<std::uint64_t>(static_cast<std::int64_t>(v)); });
}
inline void set_d3d11(void *s, const char *k, void *v) {
    self(s)->put(k, ParamKind::d3d11, [&](NrParams::Entry &e) { e.p = v; });
}
inline void set_d3d12(void *s, const char *k, void *v) {
    self(s)->put(k, ParamKind::d3d12, [&](NrParams::Entry &e) { e.p = v; });
}
inline void set_ptr(void *s, const char *k, void *v) {
    self(s)->put(k, ParamKind::ptr, [&](NrParams::Entry &e) { e.p = v; });
}
inline int get_ull(void *s, const char *k, unsigned long long *o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o) *o = static_cast<unsigned long long>(NrParams::as_number(e));
    });
}
inline int get_f(void *s, const char *k, float *o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o) *o = static_cast<float>(NrParams::as_number(e));
    });
}
inline int get_d(void *s, const char *k, double *o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o) *o = NrParams::as_number(e);
    });
}
inline int get_ui(void *s, const char *k, unsigned *o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o) *o = static_cast<unsigned>(NrParams::as_number(e));
    });
}
inline int get_i(void *s, const char *k, int *o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o) *o = static_cast<int>(NrParams::as_number(e));
    });
}
inline int get_ptr(void *s, const char *k, void **o) {
    return self(s)->get(k, [&](const NrParams::Entry &e) {
        if (o)
            *o = (e.kind == ParamKind::ptr || e.kind == ParamKind::d3d11 || e.kind == ParamKind::d3d12)
                     ? e.p
                     : reinterpret_cast<void *>(static_cast<std::uintptr_t>(e.u));
    });
}
inline void reset_params(void *s) {
    std::scoped_lock lock{self(s)->mutex};
    self(s)->entries.clear();
    self(s)->indices.clear();
}
inline void noop(void *) noexcept {}
} // namespace detail

inline void **nr_params_vtable() noexcept {
    static void *vt[24]{};
    static bool built = false;
    if (built) return vt;
    // MSVC x64 lays out overloaded virtual methods in reverse declaration order.
#pragma warning(push)
#pragma warning(disable : 4191)
    void *const sets[8] = {reinterpret_cast<void *>(&detail::set_ull),   reinterpret_cast<void *>(&detail::set_f),
                           reinterpret_cast<void *>(&detail::set_d),     reinterpret_cast<void *>(&detail::set_ui),
                           reinterpret_cast<void *>(&detail::set_i),     reinterpret_cast<void *>(&detail::set_d3d11),
                           reinterpret_cast<void *>(&detail::set_d3d12), reinterpret_cast<void *>(&detail::set_ptr)};
    void *const gets[8] = {reinterpret_cast<void *>(&detail::get_ull),   reinterpret_cast<void *>(&detail::get_f),
                           reinterpret_cast<void *>(&detail::get_d),     reinterpret_cast<void *>(&detail::get_ui),
                           reinterpret_cast<void *>(&detail::get_i),     reinterpret_cast<void *>(&detail::get_ptr),
                           reinterpret_cast<void *>(&detail::get_ptr),   reinterpret_cast<void *>(&detail::get_ptr)};
    for (int k = 0; k < 8; ++k) {
        const int slot = 7 - k;
        vt[slot] = sets[k];
        vt[8 + slot] = gets[k];
    }
    vt[16] = reinterpret_cast<void *>(&detail::reset_params);
    for (int i = 17; i < 24; ++i) vt[i] = reinterpret_cast<void *>(&detail::noop);
#pragma warning(pop)
    built = true;
    return vt;
}

inline NrParams *new_nr_params() {
    auto *p = new NrParams();
    p->vtbl = nr_params_vtable();
    return p;
}

} // namespace mhw::neural
