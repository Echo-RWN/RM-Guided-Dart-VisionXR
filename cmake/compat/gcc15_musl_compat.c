#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

long __sysconf(int name)
{
  return sysconf(name);
}

long __isoc23_strtol(const char *nptr, char **endptr, int base)
{
  return strtol(nptr, endptr, base);
}

unsigned long __isoc23_strtoul(const char *nptr, char **endptr, int base)
{
  return strtoul(nptr, endptr, base);
}

long long __isoc23_strtoll(const char *nptr, char **endptr, int base)
{
  return strtoll(nptr, endptr, base);
}

unsigned long long __isoc23_strtoull(const char *nptr, char **endptr, int base)
{
  return strtoull(nptr, endptr, base);
}

int __isoc23_sscanf(const char *str, const char *format, ...)
{
  int result;
  va_list ap;
  va_start(ap, format);
  result = vsscanf(str, format, ap);
  va_end(ap);
  return result;
}
