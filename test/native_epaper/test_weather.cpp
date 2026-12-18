#include <assert.h>
#include <initializer_list>
#include <limits>
#include "epaper_weather.h"
using namespace epaper;
int main() {
  assert(skyFor(0) == Sky::Clear);
  assert(skyFor(1) == Sky::PartlyCloudy && skyFor(2) == Sky::PartlyCloudy);
  assert(skyFor(3) == Sky::Cloudy);
  for (int code : {45,48}) assert(skyFor(code) == Sky::Fog);
  for (int code : {51,53,55,56,57,61,63,65,66,67,80,81,82}) assert(skyFor(code) == Sky::Rain);
  for (int code : {71,73,75,77,85,86}) assert(skyFor(code) == Sky::Snow);
  for (int code : {95,96,99}) assert(skyFor(code) == Sky::Thunder);
  assert(skyFor(-1) == Sky::Unknown && skyFor(100) == Sky::Unknown);
  assert(validCoordinates(0,0) && validCoordinates(-90,180));
  assert(!validCoordinates(91,0) && !validCoordinates(0,-181));
  assert(!validCoordinates(NAN,0) && !validCoordinates(0,std::numeric_limits<float>::infinity()));
  for (uint8_t minute=0; minute<60; ++minute) {
    assert(clockMinute(minute,1)==minute);
    assert(clockMinute(minute,5)%5==0 && clockMinute(minute,5)<=minute &&
           minute-clockMinute(minute,5)<5);
  }
  assert(weatherRetryMs < weatherIntervalMs && weatherIntervalMs < weatherExpiryMs);
}
