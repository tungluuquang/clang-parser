#pragma once

#include <string>
#include <vector>

namespace parser {

enum class ErrorKind {
  CompileError,
  ParseError,
  CacheMiss,
  FunctionNotFound,
  IOError,
};

struct ParserError {
  ErrorKind kind;
  std::string message;
  std::string source_path;
  int exit_code = 0;
  std::string stderr_output;
};

class ErrorCollector {
public:
  void add(ParserError error) { errors_.push_back(std::move(error)); }
  const std::vector<ParserError> &errors() const { return errors_; }
  bool has_errors() const { return !errors_.empty(); }
  bool has_compile_errors() const;

private:
  std::vector<ParserError> errors_;
};

} // namespace parser