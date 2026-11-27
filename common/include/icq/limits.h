#pragma once

#include <QtGlobal>

namespace icq::limits {

inline constexpr int kProtocolVersion = 1;

inline constexpr quint32 kMaxFrameSize = 1024u * 1024u;

inline constexpr int kMaxBodyBytes = 8 * 1024;
inline constexpr int kMaxNicknameLength = 64;
inline constexpr int kMaxAliasLength = 64;
inline constexpr int kMaxFilenameLength = 255;

inline constexpr qint64 kMaxFileSize = 50LL * 1024 * 1024;
inline constexpr int kFileChunkSize = 64 * 1024;

inline constexpr int kOfflinePageSize = 100;
inline constexpr int kHistoryPageSize = 50;

inline constexpr int kRequestTimeoutMs = 10'000;
inline constexpr int kHeartbeatIntervalMs = 30'000;
inline constexpr int kHeartbeatTimeoutMs = 90'000;

inline constexpr qint64 kUploadTtlMs = 60LL * 60 * 1000;
inline constexpr qint64 kStorageTtlMs = 7LL * 24 * 60 * 60 * 1000;
inline constexpr int kFileCleanupIntervalMs = 10 * 60 * 1000;

inline constexpr qint64 kUserQuotaBytes = 500LL * 1024 * 1024;
inline constexpr qint64 kGlobalQuotaBytes = 10LL * 1024 * 1024 * 1024;

inline constexpr int kMaxActiveTransfers = 20;

} // namespace icq::limits
