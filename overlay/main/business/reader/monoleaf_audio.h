#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct RasterImage;
bool MlAudioIsPath(const std::string& path);
std::string MlAudioTitle(const std::string& path);
std::string MlAudioChapter(const std::string& path);
bool MlAudioDecodeCover(const std::string& path,int w,int h,RasterImage& out);
std::vector<std::string> MlAudioScan(const std::string& folder = {});
// Separate mixed history: the reader's own book-only snapshot remains unchanged.
void MlActivityNote(const std::string& path);
void MlActivityRecent(std::vector<std::string>& books);
void MlAudioSaveProgress(const std::string& path,uint64_t position,uint64_t duration);
int MlAudioProgress(const std::string& path);
