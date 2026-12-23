#pragma once

// The app's private directories (Context.getFilesDir, getCacheDir, getNoBackupFilesDir): set by
// the host on Android; on the desktop $XDG_DATA_HOME/kiln/<app>/files (and no_backup) and
// $XDG_CACHE_HOME/kiln/<app>, created on first use. Paths have no trailing slash.

#include <cstdint>
#include <string>

namespace kiln::ui {

    std::string FilesDir();
    std::string CacheDir();
    std::string NoBackupFilesDir();
    // Context.getDatabasePath(name): <data dir>/databases/<name>, next to the files directory.
    // The directory exists.
    std::string DatabasePath(const std::string& name);
    // The host's directories (Android), or the app's name for the desktop ones.
    void SetAppDirectories(std::string files, std::string cache, std::string noBackup);
    // Another number after the directories change, as they do for each test: what is kept by name, not by
    // path, belongs to one of them.
    std::uint64_t AppDirectoriesRevision();
    void SetAppName(std::string name);
    // Context.getPackageName: the host's (Android), else the app's name.
    std::string PackageName();
    void SetPackageName(std::string package);

}
