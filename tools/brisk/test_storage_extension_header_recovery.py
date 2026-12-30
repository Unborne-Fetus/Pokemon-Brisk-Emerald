"""Exact production loader tested against fake flash sectors, without game playback."""
from pathlib import Path
import subprocess,tempfile
s=Path('src/save.c').read_text()
size=s[s.index('static u16 GetPokemonStorageExtensionChunkSize(u32 chunk)\n{'):s.index('// Boxes 15-20')]
start=s.index('static bool8 LoadPokemonStorageExtensionFrom(')
load=s[start:s.index('static bool8 LoadPokemonStorageExtension(void)',start)]
case=r'''
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdbool.h>
typedef uint8_t u8; typedef uint8_t bool8; typedef uint16_t u16; typedef uint32_t u32;
#define TRUE 1
#define FALSE 0
#define NUM_MAIN_STORAGE_SECTORS 9
#define NUM_STORAGE_EXTENSION_SECTORS 4
#define SECTOR_DATA_SIZE 3968
#define SECTOR_ID_HOF_1 28
#define SECTOR_SIGNATURE 0x08012025
#define STORAGE_EXTENSION_SECTOR_ID_BASE 0x100
#define min(a,b) ((a)<(b)?(a):(b))
struct PokemonStorage { u8 bytes[48604]; };
struct SaveSector { u8 data[SECTOR_DATA_SIZE]; u16 id,checksum; u32 signature; };
static struct PokemonStorage storage;
static struct PokemonStorage *gPokemonStoragePtr=&storage;
static struct SaveSector gSaveDataBuffer,flash[4];
static u16 CalculateChecksum(void *data,u16 size) {
  u16 sum=0;u8 *p=data;for(int i=0;i<size;i++)sum+=p[i];return sum;
}
''' + size + load + r'''
static bool8 readFixture(u8 physical,struct SaveSector *sector) {
  assert(physical>=28 && physical<32);*sector=flash[physical-28];return TRUE;
}
int main(void) {
  const unsigned first=NUM_MAIN_STORAGE_SECTORS*SECTOR_DATA_SIZE;
  memset(&storage,0xCC,sizeof(storage));
  // Legacy HOF metadata, even if signed, has different expected IDs.
  for(int i=0;i<4;i++){flash[i].signature=SECTOR_SIGNATURE;flash[i].id=28+i;}
  assert(!LoadPokemonStorageExtensionFrom(readFixture));
  assert(storage.bytes[first]==0xCC&&storage.bytes[sizeof(storage)-1]==0xCC);
  // Torn first header, then two intact chunks surrounding one bad checksum.
  memset(flash,0,sizeof(flash));
  for(int i=1;i<4;i++){
    flash[i].signature=SECTOR_SIGNATURE;flash[i].id=STORAGE_EXTENSION_SECTOR_ID_BASE+i;
    u16 n=GetPokemonStorageExtensionChunkSize(i);memset(flash[i].data,0x31+i,n);flash[i].checksum=CalculateChecksum(flash[i].data,n);
  }
  flash[2].checksum^=1;
  assert(LoadPokemonStorageExtensionFrom(readFixture));
  assert(storage.bytes[first-1]==0xCC);
  for(int i=0;i<4;i++){
    u16 n=GetPokemonStorageExtensionChunkSize(i);unsigned start=first+i*SECTOR_DATA_SIZE;
    u8 want=(i==1||i==3)?0x31+i:0;for(int j=0;j<n;j++)assert(storage.bytes[start+j]==want);
  }
  // Header at wrong physical position is not accepted as extension evidence.
  memset(flash,0,sizeof(flash));flash[0].signature=SECTOR_SIGNATURE;flash[0].id=STORAGE_EXTENSION_SECTOR_ID_BASE+1;
  assert(!LoadPokemonStorageExtensionFrom(readFixture));
  return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.c').write_text(case)
 subprocess.run(['cc','-std=c99','-Wall','-Wextra','-Werror',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
print('Storage extension recognition: legacy untouched, first header torn, bad checksum local only, valid later chunks preserved, wrong physical ID rejected.')
