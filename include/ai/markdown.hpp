#pragma once

#include <ostream>
#include <string>

namespace ai::md {

struct Options {
    bool color{false};
    int width{80};
};

class Renderer {
public:
    explicit Renderer(std::ostream& out, Options options = Options{});

    void feed(const std::string& chunk);
    void finish();
    void render(const std::string& text);

private:
    struct Style {
        bool bold{false};
        bool italic{false};
        bool dim{false};
        bool underline{false};
        bool strike{false};
        int fg{-1};
    };

    void process_line(const std::string& line);
    void render_inline(const std::string& text, const Style& style, bool allow_links, int depth);
    void emit(const std::string& text, const Style& style);
    void write_line(const std::string& text, const Style& style);
    std::string ansi_codes(const Style& style) const;

    std::ostream& out_;
    Options options_;
    std::string pending_;
    bool in_code_{false};
    char fence_char_{'`'};
    std::size_t fence_len_{0};
};

std::string render(const std::string& text, Options options = Options{});

} // namespace ai::md
