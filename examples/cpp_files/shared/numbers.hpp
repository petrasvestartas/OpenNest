#pragma once
// The numbers of a run, in the order in which they are added: as text for people and as JSON for
// other programs.
#include <filesystem>
#include <iosfwd>
#include <string>
#include <utility>
#include <vector>

class Numbers {
public:
    void add(const std::string& name, int value);
    void add(const std::string& name, double value); // six digits, 0.0000125 as well as 125000
    void add(const std::string& name, bool value);
    void add(const std::string& name, const std::string& text);
    void add(const std::string& name, const std::vector<std::string>& texts);

    void print(std::ostream& out) const;
    void write_json(const std::filesystem::path& file) const;

private:
    std::vector<std::pair<std::string, std::string>> entries_; // the values as JSON writes them
};

std::string percent(double share); // 0.4567 as "45.7 %"
