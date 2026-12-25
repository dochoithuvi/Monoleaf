#pragma once
inline unsigned stub_mount = 1;
inline bool SdAccessIsQuiescing() { return false; }
inline unsigned SdAccessMountGeneration() { return stub_mount; }
class SdAccessTransaction {
public:
    explicit operator bool() const { return true; }
};
