"""Regression for actual Brisk Emerald ferry routes, excluding dormant FRLG scripts."""
from pathlib import Path
import re

harbor=Path('data/maps/LilycoveCity_Harbor/scripts.inc').read_text()
def ops(src,label):
    return src.split(label+'::\n',1)[1].split('\n\n',1)[0].splitlines()

def simulate(label,item,has_bag=False,has_pc=False,space=False):
    effects=[];result=None
    for line in ops(harbor,label):
        op=line.strip()
        if op.startswith('checkitem '): assert op.endswith(item);result=has_bag
        elif op.startswith('checkpcitem '):assert op.endswith(item);result=has_pc
        elif op.startswith('goto_if_eq VAR_RESULT, TRUE, '):
            if result:return effects
        elif op=='giveitem '+item:effects.append('attempt');result=space
        elif op=='return':return effects
    raise AssertionError(label)

items=[('FLAG_RECEIVED_SS_TICKET','SSTicket','ITEM_SS_TICKET'),('FLAG_ENABLE_SHIP_SOUTHERN_ISLAND','EonTicket','ITEM_EON_TICKET'),('FLAG_ENABLE_SHIP_BIRTH_ISLAND','AuroraTicket','ITEM_AURORA_TICKET'),('FLAG_ENABLE_SHIP_FARAWAY_ISLAND','OldSeaMap','ITEM_OLD_SEA_MAP'),('FLAG_ENABLE_SHIP_NAVEL_ROCK','MysticTicket','ITEM_MYSTIC_TICKET')]
access=harbor.split('LilycoveCity_Harbor_EventScript_FerryAttendant::',1)[1].split('\n\n',1)[0]
for flag,name,item in items:
    label='BriskFerry_EventScript_Recover'+name
    assert 'call_if_set '+flag+', '+label in access
    assert access.index('goto_if_unset FLAG_SYS_GAME_CLEAR')<access.index(label)<access.index('call LilycoveCity_Harbor_EventScript_GetEonTicketState')
    assert simulate(label,item,has_bag=True)==[]
    assert simulate(label,item,has_pc=True)==[]
    assert simulate(label,item,space=False)==['attempt']
    assert simulate(label,item,space=True)==['attempt']
    assert not any(op.strip().startswith(('setflag ','clearflag ')) for op in ops(harbor,label))
for mapname,label in [('SlateportCity_Harbor','SlateportCity_Harbor_EventScript_AskForTicket'),('BattleFrontier_OutsideWest','BattleFrontier_OutsideWest_EventScript_FerryAttendant')]:
    text=Path('data/maps',mapname,'scripts.inc').read_text()
    block='\n'.join(ops(text,label))
    assert 'call_if_set FLAG_RECEIVED_SS_TICKET, BriskFerry_EventScript_RecoverSSTicket' in block
    assert block.index('call_if_set FLAG_RECEIVED_SS_TICKET')<block.index('msgbox ')
print('Five entitled ticket retries: no pre-entitlement or duplicate grants, both ownership stores, full storage, three ferry desks.')
