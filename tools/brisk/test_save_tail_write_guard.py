"""Extract the production normal/Hall of Fame switch cases and compile fault fixtures.

No ROM, emulation, game save or user bytes are used.
"""
from pathlib import Path
import subprocess
import tempfile

source = Path('src/save.c').read_text()
start = source.index('u8 HandleSavingData(')
body = source[start:source.index('u8 TrySavingData(', start)]
cases = body[body.index('    case SAVE_HALL_OF_FAME:'):body.index('    case SAVE_LINK:')]
host = '''
#include <assert.h>
#define SAVE_STATUS_OK 1
#define SAVE_STATUS_ERROR 0xff
#define SAVE_HALL_OF_FAME 1
#define SAVE_NORMAL 2
#define GAME_STAT_ENTERED_HOF 0
#define FULL_SAVE_SLOT 0xffff
static int mainResult, tailWrites, mainWrites, copies, gRamSaveSectorLocations;
static int GetGameStat(int stat){return 0;}
static void IncrementGameStat(int stat){}
static void CopyPartyAndObjectsToSave(void){copies++;}
static int WriteSaveSectorOrSlot(int x,int y){mainWrites++;return mainResult;}
static void SavePokemonStorageExtension(void){tailWrites++;}
static void Save(int type){switch(type){
''' + cases + '''
}}
int main(void){
 for(int t=1;t<=2;t++){
    copies=mainWrites=tailWrites=0;
    mainResult=SAVE_STATUS_ERROR;Save(t);
    assert(copies==1&&mainWrites==1&&tailWrites==0);
    mainResult=SAVE_STATUS_OK;Save(t);
    assert(copies==2&&mainWrites==2&&tailWrites==1);
 }
 return 0;
}
'''
with tempfile.TemporaryDirectory() as temp:
    path=Path(temp)
    (path/'test.c').write_text(host)
    subprocess.run(['cc','-std=c99','-Wall','-Werror',str(path/'test.c'),'-o',str(path/'test')],check=True)
    subprocess.run([str(path/'test')],check=True)
print('Normal/Hall of Fame save failure preserves PC tail; successful saves still commit it.')
