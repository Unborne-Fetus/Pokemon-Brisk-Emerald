"""Compile the actual production removal helper against a bounded scratch bag."""
import subprocess,tempfile
from pathlib import Path
source=Path('src/item.c').read_text()
a=source.index('static bool32 NONNULL BagPocket_RemoveItem(')
b=source.index('\nbool32 RemoveBagItem(',a)
program='''
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#define NONNULL
#define TRUE true
#define FALSE false
#define min(a,b) ((a)<(b)?(a):(b))
typedef uint32_t u32;
typedef uint16_t u16;
typedef bool bool32;
enum Item {ITEM_NONE, ITEM_POTION, ITEM_NUGGET};
struct ItemSlot {enum Item itemId; u16 quantity;};
struct BagPocket {struct ItemSlot slots[6]; u32 capacity;};
static bool failAlloc;
static void *AllocZeroed(unsigned n){return failAlloc?NULL:calloc(1,n);}
#define Free free
static struct ItemSlot BagPocket_GetSlotData(struct BagPocket *p,u32 i){return p->slots[i];}
static void BagPocket_SetSlotItemIdAndCount(struct BagPocket *p,u32 i,enum Item id,u16 n){p->slots[i]=(struct ItemSlot){n?id:ITEM_NONE,n};}
static void BagPocket_CompactItems(struct BagPocket *p){u32 j=0;for(u32 i=0;i<p->capacity;i++)if(p->slots[i].itemId!=ITEM_NONE)p->slots[j++]=p->slots[i];for(;j<p->capacity;j++)p->slots[j]=(struct ItemSlot){0};}
#define VAR_SECRET_BASE_LOW_TV_FLAGS 0
#define VAR_SECRET_BASE_LAST_ITEM_USED 1
#define SECRET_BASE_USED_BAG 1
static bool CurMapIsSecretBase(void){return false;}
static unsigned VarGet(int a){return 0;}
static void VarSet(int a,unsigned b){}
''' + source[a:b] + '''
static struct BagPocket fixture(void){return (struct BagPocket){.slots={{ITEM_POTION,3},{ITEM_NUGGET,2},{ITEM_POTION,10}},.capacity=6};}
int main(void){
 struct BagPocket p=fixture();
 assert(BagPocket_RemoveItem(&p,ITEM_POTION,5));
 assert(p.slots[0].itemId==ITEM_NUGGET&&p.slots[0].quantity==2);
 assert(p.slots[1].itemId==ITEM_POTION&&p.slots[1].quantity==8);
 assert(p.slots[2].itemId==ITEM_NONE);
 struct BagPocket before=p;
 assert(!BagPocket_RemoveItem(&p,ITEM_POTION,9));assert(memcmp(&before,&p,sizeof p)==0);
 failAlloc=true;assert(!BagPocket_RemoveItem(&p,ITEM_POTION,1));assert(memcmp(&before,&p,sizeof p)==0);
 assert(BagPocket_RemoveItem(&p,ITEM_POTION,0));assert(memcmp(&before,&p,sizeof p)==0);
 failAlloc=false;assert(BagPocket_RemoveItem(&p,ITEM_POTION,8));assert(p.slots[1].itemId==ITEM_NONE);
 // In-game capacity is 999 per stack; exact spanning bulk removal.
 p=(struct BagPocket){.slots={{ITEM_POTION,999},{ITEM_POTION,999},{ITEM_POTION,50}},.capacity=6};
 assert(BagPocket_RemoveItem(&p,ITEM_POTION,1200));assert(p.slots[0].quantity==798&&p.slots[1].quantity==50);
 return 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
 p=Path(tmp);(p/'test.c').write_text(program)
 subprocess.run(['cc','-std=c99','-Wall','-Werror',str(p/'test.c'),'-o',str(p/'test')],check=True)
 subprocess.run([str(p/'test')],check=True)
print('Production bag helper passed split-stack, bulk, insufficient, zero and allocation failure fixtures.')
