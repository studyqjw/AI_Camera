#include "recording/VideoWriter.hpp"
#include <iostream>

VideoWriter::VideoWriter(const std::string& path) : path(path) {}

bool VideoWriter::open(const std::vector<uint8_t>& header)
{
    if (file.is_open() || header.empty())
        return false;

    file.open(path, std::ios::binary | std::ios::trunc);
    if (!file)
    {
        std::cerr << "Cannot open recording: " << path << '\n';
        return false;
    }
    if (!write(header))
    {
        close();
        return false;
    }
    std::cout << "Recording to " << path << " (Ctrl+C to stop)\n";
    return true;
}

bool VideoWriter::write(const std::vector<uint8_t>& bytes)
{
    if (!file.is_open())
        return false;
    if (!bytes.empty())
        file.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    if (!file)
        std::cerr << "Cannot write recording: " << path << '\n';
    return file.good();
}

bool VideoWriter::close() noexcept
{
    if (!file.is_open())
        return true;
    file.close();
    return !file.fail();
}
