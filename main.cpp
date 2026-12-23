#include "query.h"
#include <iostream>
#include <unistd.h>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: " << argv[0] << " <database-directory>\n";
        return 1;
    }
    try {
        arc::Database database(argv[1]);
        bool interactive = ::isatty(STDIN_FILENO);
        bool failed = false;
        std::string sql;
        while (true) {
            if (interactive) std::cout << "arc> " << std::flush;
            if (!arc::readStatement(std::cin, sql)) break;
            try {
                if (!database.execute(sql, std::cout)) break;
            } catch (const std::exception& e) {
                std::cerr << "Error: " << e.what() << '\n';
                failed = true;
            }
        }
        database.flush();
        return failed ? 1 : 0;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << '\n';
        return 1;
    }
}
