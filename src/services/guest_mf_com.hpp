#pragma once

#include <windows.h>
#include <new>

namespace guest_mf {
inline LONG live_objects;

template<class T> class Ref {
    T *value_{};
public:
    explicit Ref(T *value = nullptr) { reset(value); }
    ~Ref() { reset(); }
    Ref(const Ref&) = delete;
    Ref& operator=(const Ref&) = delete;
    T *get() const { return value_; }
    T *operator->() const { return value_; }
    explicit operator bool() const { return value_ != nullptr; }
    void reset(T *value = nullptr) {
        if (value) value->AddRef();
        auto *previous = value_;
        value_ = value;
        if (previous) previous->Release();
    }
    T **put() { reset(); return &value_; }
    template<class U> HRESULT query(U *source) {
        return source ? source->QueryInterface(__uuidof(T), reinterpret_cast<void **>(put())) : E_POINTER;
    }
};

template<class T, class... Args> T *make(Args... args) {
    void *memory = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(T));
    return memory ? new(memory) T(args...) : nullptr;
}

struct Lifetime {
    LONG count{1};
    Lifetime() { InterlockedIncrement(&live_objects); }
    ~Lifetime() { InterlockedDecrement(&live_objects); }
    ULONG add() { return InterlockedIncrement(&count); }
    template<class T> ULONG release(T *object) {
        const ULONG remaining = InterlockedDecrement(&count);
        if (!remaining) {
            object->~T();
            HeapFree(GetProcessHeap(), 0, object);
        }
        return remaining;
    }
};

class Lock {
    CRITICAL_SECTION& section_;
public:
    explicit Lock(CRITICAL_SECTION& section) : section_(section) { EnterCriticalSection(&section_); }
    ~Lock() { LeaveCriticalSection(&section_); }
};
}
