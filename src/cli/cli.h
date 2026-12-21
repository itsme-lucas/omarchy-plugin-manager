#pragma once

namespace opm {

// Agent-facing command line front end for the shared core library. Returns
// the process exit code defined in types.h (0, 2, 3, 4).
class Cli {
public:
    static int run(int argc, char **argv);
};

} // namespace opm
