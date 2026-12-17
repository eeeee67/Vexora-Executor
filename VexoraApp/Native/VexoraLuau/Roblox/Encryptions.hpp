#pragma once

#include <cstdint>

// Roblox stores several Luau VM pointers using relative/XOR encodings.
// These wrappers reproduce the field encoding so Vexora's statically linked
// Luau VM can read and write the live RobloxPlayerBeta Lua state.
template <typename T> struct VMValue0
{
private:
    T Storage;

public:
    operator const T() const { return Storage; }
    void operator=(const T& Value) { Storage = Value; }
    const T operator->() const { return Storage; }
    T Get() const { return Storage; }
    void Set(const T& Value) { Storage = Value; }
};

template <typename T> struct VMValue1
{
private:
    T Storage;

public:
    operator const T() const { return (T)((uintptr_t)Storage - (uintptr_t)this); }
    void operator=(const T& Value) { Storage = (T)((uintptr_t)Value + (uintptr_t)this); }
    const T operator->() const { return operator const T(); }
    T Get() const { return operator const T(); }
    void Set(const T& Value) { operator=(Value); }
};

template <typename T> struct VMValue2
{
private:
    T Storage;

public:
    operator const T() const { return (T)((uintptr_t)this - (uintptr_t)Storage); }
    void operator=(const T& Value) { Storage = (T)((uintptr_t)this - (uintptr_t)Value); }
    const T operator->() const { return operator const T(); }
    T Get() const { return operator const T(); }
    void Set(const T& Value) { operator=(Value); }
};

template <typename T> struct VMValue3
{
private:
    T Storage;

public:
    operator const T() const { return (T)((uintptr_t)this ^ (uintptr_t)Storage); }
    void operator=(const T& Value) { Storage = (T)((uintptr_t)Value ^ (uintptr_t)this); }
    const T operator->() const { return operator const T(); }
    T Get() const { return operator const T(); }
    void Set(const T& Value) { operator=(Value); }
};

template <typename T> struct VMValue4
{
private:
    T Storage;

public:
    operator const T() const { return (T)((uintptr_t)this + (uintptr_t)Storage); }
    void operator=(const T& Value) { Storage = (T)((uintptr_t)Value - (uintptr_t)this); }
    const T operator->() const { return operator const T(); }
    T Get() const { return operator const T(); }
    void Set(const T& Value) { operator=(Value); }
};

// version-219ebb0408944973 / version-dd5930ab197f4590 Luau field encodings.
#define PROTO_LINEINFO_ENC VMValue2
#define PROTO_LOCVARS_ENC VMValue1
#define PROTO_UPVALUES_ENC VMValue1
#define PROTO_DEBUGINSN_ENC VMValue4
#define PROTO_TYPEINFO_ENC VMValue4
#define PROTO_SOURCE_ENC VMValue3
#define PROTO_ABSLINEINFO_ENC VMValue2
#define PROTO_DEBUGNAME_ENC VMValue4
#define PROTO_USERDATA_ENC VMValue2
#define UDATA_META_ENC VMValue1
#define CLOSURE_DEBUGNAME_ENC VMValue0
#define CLOSURE_CONT_ENC VMValue2
#define TSTRING_HASH_ENC VMValue1
#define LSTATE_STACKSIZE_ENC VMValue3
#define PROTO_P_ENC VMValue0

#define proto_lineinfo PROTO_LINEINFO_ENC
#define proto_debuginsn PROTO_DEBUGINSN_ENC
#define proto_typeinfo PROTO_TYPEINFO_ENC
#define proto_abslineinfo PROTO_ABSLINEINFO_ENC
#define proto_source PROTO_SOURCE_ENC
#define proto_locvars PROTO_LOCVARS_ENC
#define proto_upvalues PROTO_UPVALUES_ENC
#define proto_debugname PROTO_DEBUGNAME_ENC
#define proto_userdata PROTO_USERDATA_ENC
#define udata_meta UDATA_META_ENC
#define closure_cont CLOSURE_CONT_ENC
#define tstring_hash TSTRING_HASH_ENC
#define lstate_stacksize LSTATE_STACKSIZE_ENC
