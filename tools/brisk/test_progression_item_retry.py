"""Execute the relevant production script paths in a tiny state-only model."""
from pathlib import Path
import re

rocket=Path('data/maps/RocketHideout_B4F_Frlg/scripts.inc').read_text()
harbor=Path('data/maps/LilycoveCity_Harbor/scripts.inc').read_text()
def ops(src,label):
    lines=src.splitlines()
    start=lines.index(label+'::')+1
    return [line.strip() for line in lines[start:] if line.strip() and not line.strip().startswith('@')]

def simulate(src,label,item,has_bag=False,has_pc=False,space=False):
    effects=[];result=None
    for op in ops(src,label):
        if op.endswith('::'):
            continue
        if op.startswith('checkitem '): result=has_bag
        elif op.startswith('checkpcitem '): result=has_pc
        elif op.startswith('goto_if_eq VAR_RESULT, TRUE, '):
            if result:
                dest=op.split(', ')[-1]
                if dest=='Common_EventScript_NopReturn': return effects
                # Successful duplicate pickup removes the object but skips grant.
                return effects+simulate(src,dest,item,has_bag,has_pc,space)
        elif op.startswith('goto_if_eq VAR_RESULT, FALSE, '):
            if result is False:return effects
        elif op=='giveitem '+item:effects.append('attempt');result=space
        elif op.startswith(('removeobject ','setflag ','clearflag ')):effects.append(op)
        elif op in ('return','end'):return effects
    raise AssertionError(label)

for item,label,flag in [
    ('ITEM_SILPH_SCOPE','SilphScope','FLAG_HIDE_SILPH_SCOPE'),
    ('ITEM_LIFT_KEY','LiftKey','FLAG_HIDE_LIFT_KEY')]:
    base='RocketHideout_B4F_EventScript_'
    pickup=base+label
    recovery=base+'Recover'+label
    assert simulate(rocket,pickup,item,space=False)==['attempt']
    success=simulate(rocket,pickup,item,space=True)
    assert success[0]=='attempt' and any(x.startswith('removeobject') for x in success)
    for where in ({'has_bag':True},{'has_pc':True}):
        assert 'attempt' not in simulate(rocket,pickup,item,**where)
        assert simulate(rocket,recovery,item,**where)==[]
    assert simulate(rocket,recovery,item)==['clearflag '+flag]
    if label=='LiftKey':assert 'setflag FLAG_CAN_USE_ROCKET_HIDEOUT_LIFT' in success
assert 'call_if_defeated TRAINER_BOSS_GIOVANNI, RocketHideout_B4F_EventScript_RecoverSilphScope' in rocket
assert 'call_if_defeated TRAINER_TEAM_ROCKET_GRUNT_18, RocketHideout_B4F_EventScript_RecoverLiftKey' in rocket
label='LilycoveCity_Harbor_EventScript_RecoverMysticTicket'
assert 'call_if_set FLAG_ENABLE_SHIP_NAVEL_ROCK, '+label in harbor
assert simulate(harbor,label,'ITEM_MYSTIC_TICKET',has_bag=True)==[]
assert simulate(harbor,label,'ITEM_MYSTIC_TICKET',has_pc=True)==[]
assert simulate(harbor,label,'ITEM_MYSTIC_TICKET',space=False)==['attempt']
assert simulate(harbor,label,'ITEM_MYSTIC_TICKET',space=True)==['attempt']
print('Key pickup/recovery success, failed storage, both ownership stores, and ferry entitlement gates pass.')
