#include "sqi_inference.h"
#include <cstdio>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
int main() {
#ifdef _WIN32
  _setmode(_fileno(stdin),_O_BINARY);
  _setmode(_fileno(stdout),_O_BINARY);
#endif
  int8_t x[10];
  while (true) {
    const auto n=std::fread(x,1,sizeof(x),stdin);
    if (n==0) return std::ferror(stdin) ? 1 : 0;
    if (n!=sizeof(x)) return 2;
    int result = int(sqi_model::tree(x)) + 2*int(sqi_model::tinyMlp(x));
    if (std::putchar(result)==EOF) return 3;
  }
}
