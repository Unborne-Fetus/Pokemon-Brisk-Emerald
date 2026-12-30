"""Production bag capacity/add helpers and prize-script transaction ordering."""
from pathlib import Path
import subprocess,tempfile
src=Path('src/item.c').read_text()
a=src.index('static bool32 NONNULL BagPocket_UsesSingleStack(')
b=src.index('u32 GetFreeSpaceForItemInBag(',a)
c=src.index('static inline bool32 NONNULL CheckSlotAndUpdateCount(',b)
d=src.index('\nbool32 AddBagItem(',c)
program='''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#define TRUE true
#define FALSE false
#define NONNULL
#define MAX_BAG_ITEM_CAPACITY 999
#define min(a,b) ((a)<(b)?(a):(b))
typedef uint32_t u32;
typedef int32_t s32;
typedef uint16_t u16;
typedef bool bool32;
enum Item {ITEM_NONE, ITEM_A, ITEM_B};
enum Pocket {POCKET_ITEMS, POCKET_TM_HM, POCKET_BERRIES};
struct ItemSlot {enum Item itemId;u16 quantity;};
struct BagPocket {enum Pocket id;u32 capacity;struct ItemSlot slots[4];};
static struct ItemSlot BagPocket_GetSlotData(struct BagPocket *p,u32 i){return p->slots[i];}
static void BagPocket_SetSlotItemIdAndCount(struct BagPocket *p,u32 i,enum Item id,u16 n){p->slots[i]=(struct ItemSlot){id,n};}
static bool failAlloc;
static void *AllocZeroed(unsigned n){return failAlloc?NULL:calloc(1,n);}
#define Free free
''' + src[a:b]+src[c:d]+'''
int main(void){
 for(int type=POCKET_TM_HM;type<=POCKET_BERRIES;type++){
    struct BagPocket p={.id=type,.capacity=4,.slots={{ITEM_NONE,0},{ITEM_A,998},{ITEM_B,1}}};
    assert(BagPocket_GetFreeSpaceForItem(&p,ITEM_A)==1);
    assert(BagPocket_AddItem(&p,ITEM_A,1));assert(p.slots[0].itemId==ITEM_NONE&&p.slots[1].quantity==999);
    assert(BagPocket_GetFreeSpaceForItem(&p,ITEM_A)==0);assert(!BagPocket_AddItem(&p,ITEM_A,1));
    assert(BagPocket_GetFreeSpaceForItem(&p,ITEM_NONE)==999);
 }
 struct BagPocket p={.id=POCKET_ITEMS,.capacity=4,.slots={{ITEM_A,999}}};
 assert(BagPocket_GetFreeSpaceForItem(&p,ITEM_A)==2997);
 failAlloc=true;assert(!BagPocket_AddItem(&p,ITEM_A,1));assert(p.slots[1].itemId==ITEM_NONE);
 assert(BagPocket_AddItem(&p,ITEM_A,0));
 failAlloc=false;assert(BagPocket_AddItem(&p,ITEM_A,1000));assert(p.slots[1].quantity==999&&p.slots[2].quantity==1);
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.c').write_text(program)
 subprocess.run(['cc','-std=c99','-Wall','-Werror',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
for map,expected in [('MauvilleCity_GameCorner',8),('CeladonCity_GameCorner_PrizeRoom_Frlg',1)]:
 text=Path('data/maps',map,'scripts.inc').read_text()
 n=0
 for block in text.split('::')[1:]:
    lines=[x.strip() for x in block.splitlines()]
    for i,line in enumerate(lines):
      if line.startswith('removecoins ') and i>=2 and lines[i-2].startswith(('additem ','giveitem ','adddecoration ')):
        assert lines[i-1].startswith('goto_if_eq VAR_RESULT, FALSE, ')
        n+=1
 assert n==expected,(map,n)
print('Single-stack preflight/add agreement, allocation failure and nine prize grants-before-charge paths pass.')
