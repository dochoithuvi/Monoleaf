#pragma once
#include <string>
#include <vector>
#include <cstdint>

struct RasterImage;
bool MlAudioIsPath(const std::string& path);
std::string MlAudioTitle(const std::string& path);
std::string MlAudioChapter(const std::string& path);
std::string MlAudioSubtitle(const std::string& path);
std::string MlAudioBookKey(const std::string& path);
// Folder above the book (author, series), or empty.
std::string MlAudioShelf(const std::string& path);
std::string MlAudioPlaybackPath(const std::string& path);
std::vector<std::string> MlAudioLibrary(const std::vector<std::string>& tracks);
std::vector<std::string> MlAudioChapters(const std::string& path);
// The user asked for a new look at the card: covers and "no cover" answers in memory are not used again.
void MlAudioForgetCovers();
// Worker, with the card: a cover from memory (GetListThumbnailNow) is still the one of this file.
bool MlAudioCoverCurrent(const std::string& path,size_t bytes,int64_t version);
bool MlAudioDecodeCover(const std::string& path,int w,int h,RasterImage& out);
std::vector<std::string> MlAudioScan(const std::string& folder = {}, bool* ready = nullptr);
// Separate mixed history: the reader's own book-only snapshot remains unchanged.
void MlActivityNote(const std::string& path);
void MlActivityRecent(std::vector<std::string>& books);
void MlAudioSaveProgress(const std::string& path,uint64_t position,uint64_t duration);
int MlAudioProgress(const std::string& path);

// Persist exact position for the most recently played chapter.
bool MlAudioResume(const std::string& path,uint64_t& position,uint64_t& duration);
