#include <cerrno>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <sys/stat.h>
#include "misc/file_processing.h"
#include "logger/check.h"

static std::string EnsureTrailingSlash(const std::string &path)
{
    if (path.empty())
    {
        return "/";
    }
    char lastChar = path.back();
    if (lastChar != '/' && lastChar != '\\')
    {
        return path + "/";
    }
    return path;
}

void beamedge::SplitFile(const std::string &fullpath, std::string *dir, std::string *filename, std::string *extension)
{
    size_t slash_pos = fullpath.find_last_of("/\\");
    size_t dot_pos = fullpath.find_last_of('.');
    if (dir != nullptr)
    {
        if (slash_pos == std::string::npos)
            *dir = ""; /* directory not found */
        else
            *dir = fullpath.substr(0, slash_pos + 1); /* string before '/' */
    }
    if (filename != nullptr)
    {
        size_t name_start = (slash_pos == std::string::npos) ? 0 : slash_pos + 1;
        size_t name_end = fullpath.length(); /* string after '/' */
        if (dot_pos != std::string::npos && dot_pos > slash_pos)
            name_end = dot_pos;
        *filename = fullpath.substr(name_start, name_end - name_start);
    }
    if (extension != nullptr)
    {
        if (dot_pos != std::string::npos && dot_pos > slash_pos)
            *extension = fullpath.substr(dot_pos + 1);
        else
            *extension = "";
    }
}

std::string beamedge::FileAbsolutePath(const std::string &path, const std::string &filename)
{
    std::string normalized_path = EnsureTrailingSlash(path);
    return normalized_path + filename;
}

std::string beamedge::AddPath(const std::string &base_path, const std::string &added_path)
{
    std::string normalized_base = EnsureTrailingSlash(base_path);
    return normalized_base + added_path;
}

bool beamedge::MakeDir(const std::string &dir)
{
    PARAM_CHECK(!dir.empty(), "misc", " dir empty.");
    std::string path;
    std::stringstream ss(dir);
    std::string segment;
    while (std::getline(ss, segment, '/'))
    {
        if (segment.empty())
            continue;
        if (path.empty())
            path = segment;
        else
            path = path + "/" + segment;
        if (!PathExist(path))
        {
            RUNTIME_CHECK(::mkdir(path.c_str(), 0777) == 0 || errno == EEXIST,
                          "misc",
                          " failed to mkdir: " + path);
        }
    }
    return true;
}

bool beamedge::PathExist(const std::string &path)
{
    struct stat info;
    if (stat(path.c_str(), &info) != 0)
        return false;
    return S_ISDIR(info.st_mode);
}

bool beamedge::FileExist(const std::string &file)
{
    struct stat info;
    if (stat(file.c_str(), &info) != 0)
        return false;
    return S_ISREG(info.st_mode);
}

bool beamedge::SaveToCSV(const std::vector<double> &data, const std::string &filename)
{
    if (data.empty())
    {
        return true;
    }
    std::string dir;
    beamedge::SplitFile(filename, &dir, nullptr, nullptr);
    if (!dir.empty() && !beamedge::PathExist(dir))
    {
        beamedge::MakeDir(dir);
    }
    std::ofstream file(filename);
    if (!file.is_open())
    {
        return false;
    }
    file << std::fixed << std::setprecision(20);
    for (const auto &value : data)
    {
        file << value << "\n";
    }
    file.close();
    return true;
}

bool beamedge::SaveToCSV(const std::vector<std::vector<double>> &data, const std::string &filename)
{
    if (data.empty())
        return true;
    size_t row_count = data[0].size();
    for (size_t i = 1; i < data.size(); ++i)
    {
        if (data[i].size() != row_count)
            return false;
    }
    std::string dir;
    beamedge::SplitFile(filename, &dir, nullptr, nullptr);
    if (!dir.empty() && !beamedge::PathExist(dir))
    {
        beamedge::MakeDir(dir);
    }
    std::ofstream file(filename);
    if (!file.is_open())
        return false;
    file << std::fixed << std::setprecision(20);
    for (size_t r = 0; r < row_count; ++r)
    {
        for (size_t c = 0; c < data.size(); ++c)
        {
            file << data[c][r];
            if (c + 1 < data.size())
                file << ",";
        }
        file << "\n";
    }
    file.close();
    return true;
}

bool beamedge::SaveToCSV_complex(const std::vector<std::complex<double>> &data, const std::string &filename)
{
    if (data.empty())
    {
        return true;
    }
    std::string dir;
    beamedge::SplitFile(filename, &dir, nullptr, nullptr);
    if (!dir.empty() && !beamedge::PathExist(dir))
    {
        beamedge::MakeDir(dir);
    }
    std::ofstream file(filename);
    if (!file.is_open())
    {
        return false;
    }
    file << "real,imag\n";
    file << std::fixed << std::setprecision(20);
    for (const auto &value : data)
    {
        file << value.real() << "," << value.imag() << "\n";
    }
    file.close();
    return true;
}
