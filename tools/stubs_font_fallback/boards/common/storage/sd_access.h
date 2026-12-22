#pragma once
bool SdAccessIsQuiescing();
class SdAccessTransaction { public: explicit operator bool() const { return true; } };
unsigned SdAccessMountGeneration();
