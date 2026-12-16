#pragma once

#include <functional>
#include <string>

namespace pos::hardware {

// USB HID keyboard-wedge barcode scanner listener.
// The scanner behaves like a keyboard: rapid keystrokes terminated by Enter.
// Feed every keypress here; when Enter arrives the buffered code is emitted
// via the callback (typically: look up barcode -> add to cart).
class BarcodeScanner {
public:
    using ScanCallback = std::function<void(const std::string& barcode)>;

    explicit BarcodeScanner(ScanCallback cb) : cb_(std::move(cb)) {}

    // Returns true if the key completed a scan (Enter pressed).
    bool feed_key(char c) {
        if (c == '\r' || c == '\n') {
            if (!buffer_.empty() && cb_) cb_(buffer_);
            buffer_.clear();
            return true;
        }
        if (c >= 32 && c < 127) buffer_.push_back(c);
        return false;
    }

    // Feed a whole code (e.g. text captured by the UI input box) and, by
    // default, finish it as if the scanner pressed Enter. The characters are
    // preserved in the buffer until the terminating Enter is processed, so a
    // hardware wedge and a typed/pasted code take the exact same path.
    void feed_text(const std::string& text, bool submit = true) {
        for (char c : text) feed_key(c);
        if (submit) feed_key('\r');
    }

    const std::string& pending() const { return buffer_; }
    void clear() { buffer_.clear(); }

private:
    std::string buffer_;
    ScanCallback cb_;
};

} // namespace pos::hardware
