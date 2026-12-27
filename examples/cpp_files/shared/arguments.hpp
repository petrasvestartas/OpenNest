#pragma once
// The command line of the examples: one file, and options as "--name value".
#include <initializer_list>
#include <map>
#include <string>

class Arguments {
public:
    // Throws std::runtime_error for an option that is not in `names`, for one without a value, and
    // without a file.
    Arguments(int count, char** words, std::initializer_list<const char*> names);

    const std::string& file() const {
        return file_;
    }

    std::string text(const std::string& name, const std::string& otherwise) const;
    // Throws std::runtime_error when the value is no number between smallest and largest.
    double number(
        const std::string& name,
        double otherwise,
        double smallest,
        double largest
    ) const;
    int whole_number(
        const std::string& name,
        int otherwise,
        int smallest,
        int largest
    ) const;

private:
    std::string file_;
    std::map<std::string, std::string> values_;
};
