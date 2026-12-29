#include "svg_numbers.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <vector>

void NumberReader::skip_space() {
    while (at_ < text_.size() && (std::isspace((unsigned char)text_[at_]) || text_[at_] == ','))
        ++at_;
}

void NumberReader::skip_sign() {
    if (at_ < text_.size() && (text_[at_] == '-' || text_[at_] == '+'))
        ++at_;
}

void NumberReader::skip_digits() {
    while (at_ < text_.size() && std::isdigit((unsigned char)text_[at_]))
        ++at_;
}

bool NumberReader::at_end() {
    skip_space();
    return at_ == text_.size();
}

bool NumberReader::at_letter() {
    return !at_end() && std::isalpha((unsigned char)text_[at_]);
}

double NumberReader::next() {
    skip_space();
    const size_t start = at_;
    skip_sign();
    skip_digits();

    if (at_ < text_.size() && text_[at_] == '.') {
        ++at_;
        skip_digits();
    }

    const bool exponent = at_ + 1 < text_.size() && std::tolower((unsigned char)text_[at_]) == 'e';

    if (exponent && text_[at_ + 1] != 'm') { // "2em" is a length
        ++at_;
        skip_sign();
        skip_digits();
    }

    if (at_ == start)
        throw std::runtime_error("A number is missing in \"" + text_.substr(0, 40) + "\".");

    return std::stod(text_.substr(start, at_ - start));
}

bool NumberReader::flag() {
    skip_space();
    return at_ < text_.size() && text_[at_++] == '1';
}

namespace {

constexpr double pi = 3.14159265358979323846;

Matrix one_transform(const std::string& name, const std::vector<double>& n) {
    const auto value = [&](size_t i, double otherwise) {
        if (i < n.size())
            return n[i];

        return otherwise;
    };
    const double angle = value(0, 0) * pi / 180;

    if (name == "matrix" && n.size() == 6)
        return {n[0],
            n[1],
            n[2],
            n[3],
            n[4],
            n[5]};

    if (name == "translate")
        return {1,
            0,
            0,
            1,
            value(0, 0),
            value(1, 0)};

    if (name == "scale")
        return {value(0, 1),
            0,
            0,
            value(1, value(0, 1)),
            0,
            0};

    if (name == "skewX")
        return {1,
            0,
            std::tan(angle),
            1,
            0,
            0};

    if (name == "skewY")
        return {1,
            std::tan(angle),
            0,
            1,
            0,
            0};

    if (name == "rotate") {
        const Matrix turn{std::cos(angle),
            std::sin(angle),
            -std::sin(angle),
            std::cos(angle),
            0,
            0};
        const Matrix there{1,
            0,
            0,
            1,
            value(1, 0),
            value(2, 0)};
        const Matrix back{1,
            0,
            0,
            1,
            -value(1, 0),
            -value(2, 0)};

        return there.after(turn).after(back);
    }

    throw std::runtime_error("Unknown transform \"" + name + "\".");
}

} // namespace

Matrix read_transform(const std::string& text) {
    Matrix result;

    for (size_t open = text.find('('), start = 0; open != std::string::npos;
        open = text.find('(', start)) {
        const size_t close = text.find(')', open);

        if (close == std::string::npos)
            throw std::runtime_error("A \")\" is missing in \"" + text + "\".");

        std::string name = text.substr(start, open - start);
        name.erase(
            std::remove_if(
                name.begin(), name.end(),
                [](unsigned char c) {
                    return !std::isalpha(c);
                }
            ),
            name.end()
        );
        NumberReader reader(text.substr(open + 1, close - open - 1));
        std::vector<double> numbers;

        while (!reader.at_end())
            numbers.push_back(reader.next());

        result = result.after(one_transform(name, numbers));
        start = close + 1;
    }

    return result;
}
