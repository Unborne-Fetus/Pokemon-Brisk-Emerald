"""Check production script branches for the earned-only Fortree key recovery."""
from pathlib import Path
base=Path("data/maps/FortreeCity_PokemonCenter_1F/scripts.inc").read_text()
section=base.split("FortreeCity_PokemonCenter_1F_EventScript_Boy::",1)[1].split("\n\n",1)[0]
def model(earned,bag,pc):
    result=False
    for line in section.splitlines():
        op=line.strip()
        if op.startswith("goto_if_unset FLAG_RECEIVED_DEVON_SCOPE"):
            if not earned:return "normal"
        elif op=="checkitem ITEM_DEVON_SCOPE":result=bag
        elif op=="checkpcitem ITEM_DEVON_SCOPE":result=pc
        elif op.startswith("goto_if_eq VAR_RESULT, TRUE,"):
            if result:return "stored" if op.endswith("StoredScope") else "normal"
        elif op=="giveitem ITEM_DEVON_SCOPE":return "retry"
    raise AssertionError("unexpected flow")
for earned in (False,True):
 for bag in (False,True):
  for pc in (False,True):
    expected="normal" if not earned or bag else "stored" if pc else "retry"
    assert model(earned,bag,pc)==expected
for path,label in [('data/maps/FortreeCity/scripts.inc','FortreeCity_EventScript_Kecleon'),('data/scripts/kecleon.inc','EventScript_Kecleon')]:
    text=Path(path).read_text().split(label+'::',1)[1].split("\n\n",1)[0]
    assert text.index("checkitem ITEM_DEVON_SCOPE")<text.index("goto_if_set FLAG_RECEIVED_DEVON_SCOPE, BriskProgression_EventScript_MissingDevonScope")
    assert "giveitem" not in text
print("Devon Scope: eight entitlement/ownership combinations and two missing-item hints pass.")
