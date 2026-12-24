#include <cstdio>

#include "libxr.hpp"
#include "xrobot_main.hpp"

int main()
{
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  LibXR::PlatformInit();
  XROBOT_MAIN();
}
