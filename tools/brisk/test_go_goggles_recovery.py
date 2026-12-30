"""The earned-only Go-Goggles retry must not unlock the desert by itself."""
from pathlib import Path
path=Path('data/maps/LavaridgeTown_PokemonCenter_1F/scripts.inc')
block=path.read_text().split("LavaridgeTown_PokemonCenter_1F_EventScript_Gentleman::",1)[1].split('\n\n',1)[0]
def model(earned,bag,pc):
    result=False
    for line in block.splitlines():
        op=line.strip()
        if op.startswith("goto_if_unset FLAG_RECEIVED_GO_GOGGLES"):
            if not earned:return "normal"
        elif op=="checkitem ITEM_GO_GOGGLES":result=bag
        elif op=="checkpcitem ITEM_GO_GOGGLES":result=pc
        elif op.startswith("goto_if_eq VAR_RESULT, TRUE,"):
            if result:return "stored" if op.endswith("Stored") else "normal"
        elif op=="giveitem ITEM_GO_GOGGLES":return "retry"
    raise AssertionError("unexpected flow")
for earned in (False,True):
 for bag in (False,True):
  for pc in (False,True):
    assert model(earned,bag,pc)==("normal" if not earned or bag else "stored" if pc else "retry")
route=Path('data/maps/Route111/scripts.inc').read_text()
trigger=route.split('Route111_EventScript_ViciousSandstormTrigger::',1)[1].split('\n\n',1)[0]
assert 'checkitem ITEM_GO_GOGGLES' in trigger
assert 'goto_if_eq VAR_RESULT, FALSE, Route111_EventScript_PreventRouteAccess' in trigger
for lab in ['Route111_EventScript_PreventRouteAccess','Route111_EventScript_MissingGoggles']:
    assert 'goto Route111_EventScript_PushAwayFromDesert' in route.split(lab+'::',1)[1].split('\n\n',1)[0]
assert 'giveitem ITEM_GO_GOGGLES' not in route
print("Go-Goggles: eight entitlement/ownership combinations; all original desert pushes remain active.")
