#include "arguments.hpp"

#include <algorithm>
#include <stdexcept>

Arguments::Arguments(int count, char** words, std::initializer_list<const char*> names) {
    for (int i = 1; i < count; ++i) {
        const std::string word = words[i];
        const bool is_option = word.rfind("--", 0) == 0;

        if (!is_option && !file_.empty())
            throw std::runtime_error("Only one file at a time.");

        if (!is_option) {
            file_ = word;
            continue;
        }

        if (std::find(names.begin(), names.end(), word) == names.end())
            throw std::runtime_error("Unknown option " + word);

        if (i + 1 == count)
            throw std::runtime_error(word + " needs a value.");

        values_[word] = words[++i];
    }

    if (file_.empty())
        throw std::runtime_error("Which file?");
}

std::string Arguments::text(const std::string& name, const std::string& otherwise) const {
    const auto entry = values_.find(name);

    if (entry == values_.end())
        return otherwise;

    return entry->second;
}

double Arguments::number(
    const std::string& name,
    double otherwise,
    double smallest,
    double largest
) const {
    const auto entry = values_.find(name);

    if (entry == values_.end())
        return otherwise;

    try {
        size_t read = 0;
        const double value = std::stod(entry->second, &read);

        if (read == entry->second.size() && value >= smallest && value <= largest)
            return value;
    } catch (const std::exception&) { // not a number at all
    }

    throw std::runtime_error(name + " cannot be \"" + entry->second + "\".");
}

int Arguments::whole_number(
    const std::string& name,
    int otherwise,
    int smallest,
    int largest
) const {
    const double value = number(
        name,
        otherwise,
        smallest,
        largest
    );

    if (value != (int)value)
        throw std::runtime_error(name + " has to be a whole number.");

    return (int)value;
}
