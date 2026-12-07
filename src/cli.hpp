#ifndef CHAPTER_EDITOR_CLI_HPP
#define CHAPTER_EDITOR_CLI_HPP

#include <string>

constexpr const char* kAppVersion = "2.1";

struct CliOptions {
    std::string inputFile;
    std::string outputMkv;
    std::string chaptersXml;
    std::string loadXml;
    std::string defaultLang = "eng";
    std::string hwdec = "auto-safe";
    bool explicitChaptersXml = false;
    bool overwrite = false;
    bool showHelp = false;
    bool showVersion = false;
};

void printUsage(const char* argv0);

// Parses command-line arguments and fills in default output paths next to the input file.
bool parseArgs(int argc, char* argv[], CliOptions& opts, std::string& errorMsg);

// Rejects option combinations where saving would overwrite the source video or another output.
bool validateOutputPaths(const CliOptions& opts, std::string& errorMsg);

#endif // CHAPTER_EDITOR_CLI_HPP
