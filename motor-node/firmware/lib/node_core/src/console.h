#pragma once
// Text console on USB CDC (or the debug UART). Commands are turned into the
// same protocol frames the bus delivers, so the console and a CAN host can
// never disagree about what a command does. Type "help" for the list.
#include <stddef.h>
#include <stdint.h>

#include "node.h"

namespace node {

class Output {
public:
    virtual ~Output() {}
    virtual void write(const char* s) = 0;
};

class Console {
public:
    Console(Node& n, Output& out) : node_(n), out_(out) {}
    void feed(char c);             // one received character
    void execute(char* line);      // one full command line (modified in place)

private:
    void printf(const char* fmt, ...);
    void result(mcan::CmdResult r);
    void frame(const mcan::Frame& f) { result(node_.handleFrame(f, Node::Source::Console)); }
    void status();
    void listParams();
    void paramReply(const mcan::ParamValueMsg& m);
    void driver();

    Node& node_;
    Output& out_;
    char line_[96];
    size_t len_ = 0;
};

const char* stateName(mcan::State s);
const char* errorName(mcan::Error e);
const char* resultName(mcan::CmdResult r);

}  // namespace node
