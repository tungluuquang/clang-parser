// auto_decltype.cpp — placeholder-type (`auto` / `decltype(expr)`) resolution
// test data.
//
// `auto` is deduced by Clang before serialization, so it never renders as a
// placeholder (`auto size` -> `size_type`). `decltype(...)` keeps the
// as-written spelling in `type` and gains a resolved `effective_type` /
// `return_effective_type` tier (emitted only when it differs from the
// spelling). Unrelated typedefs inside a decltype must survive resolution
// (`decltype(MyInt())` -> `MyInt`, not the canonical `int`).

#include <string>

struct Box {
  int payload;
};

Box make_box() { return Box{1}; }

template <typename T>
struct Wrap {
  T value;
};

typedef int MyInt;

struct Holder {
  decltype(make_box()) g;
  decltype(0) *p;
};

void h(Wrap<decltype(0)> p, decltype(0) *q, const decltype(make_box()) &r,
       std::string s) {
  decltype(0) local = 1;
  auto size = s.size();
  (void)p;
  (void)q;
  (void)r;
  (void)local;
  (void)size;
}

Wrap<decltype(make_box())> gw;

decltype(0) ret_decl() { return 7; }

// A typedef inside decltype must survive resolution: effective_type is
// `MyInt`, not the canonical `int`.
decltype(MyInt()) rdecl() { return 1; }

int main() { return 0; }