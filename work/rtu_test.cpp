#include "../outputs/firmware/ddsu666_wifi/rtu.h"
#include <cassert>
#include <cmath>
#include <iostream>

int main() {
  uint8_t tx[16];
  const uint8_t readExample[] = {1,3,0,12,0,2,0x04,0x08};
  assert(rtu::readFrame(tx,1,12,2) == sizeof(readExample));
  assert(memcmp(tx,readExample,sizeof(readExample)) == 0);
  const uint8_t writeExample[] = {1,0x10,0,0,0,3,6,0,2,0x13,0x88,0,10};
  assert(rtu::crc(writeExample,sizeof(writeExample)) == 0xe99b);
  assert(rtu::writeFrame(tx,3,2,1) == 11);
  assert(tx[0]==3 && tx[1]==0x10 && tx[2]==0 && tx[3]==2 && tx[6]==2 && tx[8]==1);
  assert(rtu::valid(tx,11));
  tx[8]^=1; assert(!rtu::valid(tx,11));

  uint8_t reply[] = {3,3,4,0x43,0x5c,0,0,0,0}; // 220.0 IEEE754
  rtu::seal(reply,7);
  assert(rtu::readReply(reply,9,3,2));
  assert(!rtu::readReply(reply,9,1,2));
  assert(!rtu::readReply(reply,9,3,1));
  assert(!rtu::readReply(reply,8,3,2));
  assert(rtu::fp32(reply+3) == 220.0f);
  uint8_t swapped[] = {0,0,0x43,0x5c};
  assert(rtu::fp32(swapped,true) == 220.0f);
  uint8_t nan[] = {0x7f,0xc0,0,0};
  assert(std::isnan(rtu::fp32(nan)));
  uint8_t ack[] = {3,0x10,0,6,0,1,0,0}; rtu::seal(ack,6);
  assert(rtu::writeReply(ack,8,3,6));
  assert(!rtu::writeReply(ack,8,3,12));
  uint8_t exception[] = {3,0x83,2,0,0}; rtu::seal(exception,3);
  assert(rtu::valid(exception,5));
  assert(!rtu::readReply(exception,5,3,2));
  std::cout << "RTU checks passed: official CRC vectors, framing, corruption, wrong slave/register/count, exceptions, float word order.\n";
}
