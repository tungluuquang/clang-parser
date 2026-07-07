#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define GREETING "hello"

int use_macros() {
  return MAX(1, 2);
}

const char *greeting() {
  return GREETING;
}