// Tiny error-handling vocabulary. Every fallible core call returns Status or
// Result<T> so failures always carry a human-readable reason to the UI.
#pragma once

#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace lb {

struct Error {
  std::string message;
};

inline Error err(std::string msg) { return Error{std::move(msg)}; }

template <typename T>
class Result {
 public:
  Result(T value) : v_(std::move(value)) {}
  Result(Error e) : v_(std::move(e)) {}

  bool ok() const { return std::holds_alternative<T>(v_); }
  explicit operator bool() const { return ok(); }
  T& value() { return std::get<T>(v_); }
  const T& value() const { return std::get<T>(v_); }
  T* operator->() { return &value(); }
  const T* operator->() const { return &value(); }
  T& operator*() { return value(); }
  const std::string& error() const { return std::get<Error>(v_).message; }

 private:
  std::variant<T, Error> v_;
};

class Status {
 public:
  Status() = default;
  Status(Error e) : err_(std::move(e.message)) {}
  static Status Ok() { return {}; }
  bool ok() const { return !err_.has_value(); }
  explicit operator bool() const { return ok(); }
  const std::string& error() const { return *err_; }

 private:
  std::optional<std::string> err_;
};

}  // namespace lb

#define LB_TRY(expr)                                    \
  do {                                                  \
    auto _lb_s = (expr);                                \
    if (!_lb_s.ok()) return ::lb::err(_lb_s.error());   \
  } while (0)
