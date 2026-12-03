#!/usr/bin/env python3
"""Audit Brisk's default legendary acquisition sources and static encounter tiles.

Checks map data, not a substitute for playing through story/HM puzzles. Local
flood fills start at existing warps/connection borders; dynamic battle scenes
and puzzle-controlled native encounters retain their original scripts.
"""
from collections import defaultdict, deque
import argparse
import json
from pathlib import Path
import re
import struct

ROOT = Path(__file__).resolve().parents[2]
LEGENDS = """ARTICUNO ZAPDOS MOLTRES MEWTWO MEW RAIKOU ENTEI SUICUNE LUGIA HO_OH CELEBI
REGIROCK REGICE REGISTEEL LATIAS LATIOS KYOGRE GROUDON RAYQUAZA JIRACHI DEOXYS
UXIE MESPRIT AZELF DIALGA PALKIA HEATRAN REGIGIGAS GIRATINA CRESSELIA PHIONE
MANAPHY DARKRAI SHAYMIN ARCEUS VICTINI COBALION TERRAKION VIRIZION TORNADUS
THUNDURUS RESHIRAM ZEKROM LANDORUS KYUREM KELDEO MELOETTA GENESECT XERNEAS
YVELTAL ZYGARDE DIANCIE HOOPA VOLCANION TYPE_NULL SILVALLY TAPU_KOKO TAPU_LELE
TAPU_BULU TAPU_FINI COSMOG COSMOEM SOLGALEO LUNALA NIHILEGO BUZZWOLE PHEROMOSA
XURKITREE CELESTEELA KARTANA GUZZLORD NECROZMA MAGEARNA MARSHADOW POIPOLE
NAGANADEL STAKATAKA BLACEPHALON ZERAORA MELTAN MELMETAL ZACIAN ZAMAZENTA
ETERNATUS KUBFU URSHIFU ZARUDE REGIELEKI REGIDRAGO GLASTRIER SPECTRIER CALYREX
ENAMORUS WO_CHIEN CHIEN_PAO TING_LU CHI_YU KORAIDON MIRAIDON OKIDOGI MUNKIDORI
FEZANDIPITI OGERPON TERAPAGOS PECHARUNT""".split()


# These nine gifts used to be handed out by Hoenn Gym NPCs. The authored label
# and actual NPC hook are both checked, so dead/unreachable gift labels fail.
TOWN_GIFTS = {
    'TERRAKION': ('RustboroCity', 'FatMan', 20, 'FLAG_BADGE01_GET', 'man north of Devon Corp.; Stone Badge'),
    'VIRIZION': ('DewfordTown', 'Woman', 30, 'FLAG_BADGE02_GET', 'woman west of the pier; Knuckle Badge'),
    'ZAPDOS': ('MauvilleCity', 'RichBoy', 40, 'FLAG_BADGE03_GET', 'boy north of the Poké Mart; Dynamo Badge'),
    'VOLCANION': ('LavaridgeTown', 'HotSpringsOldWoman1', 50, 'FLAG_BADGE04_GET', 'woman in the hot springs; Heat Badge'),
    'REGIGIGAS': ('PetalburgCity', 'Gentleman', 50, 'FLAG_BADGE05_GET', 'gentleman east of the Gym; Balance Badge and valid Enigma Berry e-Reader data'),
    'TORNADUS': ('FortreeCity', 'OldMan', 50, 'FLAG_BADGE06_GET', 'elder southeast of the Pokémon Center; Feather Badge'),
    'HOOPA_CONFINED': ('MossdeepCity_SpaceCenter_1F', 'Scientist', 60, 'FLAG_BADGE07_GET', 'Space Center scientist; Mind Badge'),
    'KELDEO': ('SootopolisCity', 'Woman2', 50, 'FLAG_BADGE08_GET', 'woman east of the Pokémon Center; Rain Badge'),
    'BLACEPHALON': ('MossdeepCity', 'NinjaBoy', 30, 'TRAINER_KATHLEEN', 'boy south of the city sign; defeat Kathleen in the Gym'),
}


def check_town_gifts(layouts, maps):
    errors = []
    locations = {data['name']: data for data in maps.values()}
    scripts = {name: path.read_text() for name in locations
               if (path := ROOT / 'data/maps' / name / 'scripts.inc').exists()}
    flags = (ROOT / 'include/constants/flags.h').read_text()
    assigned = set()
    if not re.search(r'^#define FLAG_BRISK_TOWN_GIFT_RULES_FROM_START\s+0x49C\b', flags, re.M):
        errors.append('Missing permanent marker for new saves using town-gift rules')
    intro = scripts['InsideOfTruck'].partition('InsideOfTruck_EventScript_SetIntroFlags::')[2]
    if 'setflag FLAG_BRISK_TOWN_GIFT_RULES_FROM_START' not in intro.split('\n\tend', 1)[0]:
        errors.append('New-game intro does not enable town-gift rules for fresh saves')
    for species, (name, npc, level, gate, _) in TOWN_GIFTS.items():
        label = name + '_EventScript_'
        suffix = species.removesuffix('_CONFINED').title()
        actual = [(m, int(lv)) for m, text in scripts.items()
                  for lv in re.findall(rf'^\s*givemon SPECIES_{species}, (\d+)\b', text, re.M)]
        if actual != [(name, level)]:
            errors.append(f'{species}: expected one level-{level} gift at {name}, found {actual}')
        hook = label + npc
        offer, give = label + 'Offer' + suffix, label + 'Give' + suffix
        flag = 'FLAG_CLAIMED_BRISK_GYM_GIFT_' + species
        slot = re.search(rf'^#define {flag}\s+(0x[0-9A-F]+)', flags, re.M)
        if slot is None or slot[1] in assigned:
            errors.append(f'{species}: missing or shared permanent claim flag')
        else:
            assigned.add(slot[1])
        objs = [obj for obj in locations[name]['object_events'] if obj['script'] == hook]
        local_tiles = reachable(locations[name], layouts, maps)
        if len(objs) != 1 or not any(
            (objs[0]['x'] + dx, objs[0]['y'] + dy) in local_tiles
            for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1))
        ):
            errors.append(f'{species}: gift NPC does not have one reachable placement')
        text = scripts.get(name, '')
        if f'{hook}::\n\tcall {offer}\n' not in text:
            errors.append(f'{species}: no gift call from {hook}')
        offer_text = text.partition(f'{offer}::\n')[2].partition(f'{offer}Ineligible::')[0]
        gate_cmd = 'goto_if_not_defeated' if gate.startswith('TRAINER_') else 'goto_if_unset'
        guards = (f'{gate_cmd} {gate}, {offer}Ineligible', f'goto_if_set {flag}, {offer}Ineligible',
                  f'goto_if_set FLAG_BRISK_TOWN_GIFT_RULES_FROM_START, {give}',
                  f'getcaughtmon SPECIES_{species}', f'goto_if_eq VAR_RESULT, TRUE, {offer}Ineligible',
                  f'goto {give}')
        if not all(guard in offer_text for guard in guards):
            errors.append(f'{species}: missing original progression gate or repeat-gift guard')
        if species == 'REGIGIGAS' and ('specialvar VAR_RESULT, IsEnigmaBerryValid' not in offer_text
                                      or f'goto_if_eq VAR_RESULT, FALSE, {offer}Ineligible' not in offer_text):
            errors.append('REGIGIGAS: no Enigma Berry card prerequisite')
        delivery = text.partition(f'{give}::\n')[2].split('\n\tend', 1)[0]
        required = (f'givemon SPECIES_{species}, {level}',
                    'goto_if_eq VAR_RESULT, MON_CANT_GIVE, Common_EventScript_NoMoreRoomForPokemon',
                    f'setflag {flag}', 'call Common_EventScript_ReceivedGiftPokemon')
        positions = [delivery.find(cmd) for cmd in required]
        if min(positions) < 0 or positions != sorted(positions):
            errors.append(f'{species}: claim must be recorded only after successful delivery')
    return errors


def family(species):
    return next((name for name in sorted(LEGENDS, key=len, reverse=True)
                 if species == name or species.startswith(name + '_')), None)


def load_maps():
    layouts = {row['id']: row for row in json.loads((ROOT / 'data/layouts/layouts.json').read_text())['layouts']}
    maps = {}
    for path in (ROOT / 'data/maps').glob('*/map.json'):
        data = json.loads(path.read_text())
        maps[data['id']] = data
    return layouts, maps


def grid(data, layouts, override=None):
    layout = layouts[override or data['layout']]
    raw = (ROOT / layout['blockdata_filepath']).read_bytes()
    return layout['width'], layout['height'], struct.unpack('<' + 'H' * (len(raw) // 2), raw)


def reachable(data, layouts, maps, override=None):
    width, height, blocks = grid(data, layouts, override)
    def walkable(x, y):
        return 0 <= x < width and 0 <= y < height and not blocks[y * width + x] & 0xC00
    seeds = set()
    for warp in data['warp_events']:
        for x, y in ((warp['x'], warp['y']), (warp['x'], warp['y'] + 1)):
            if walkable(x, y):
                seeds.add((x, y))
    for connection in data.get('connections') or []:
        other_width, other_height, _ = grid(maps[connection['map']], layouts)
        direction, offset = connection['direction'], connection['offset']
        if direction in ('left', 'right'):
            x = 0 if direction == 'left' else width - 1
            seeds.update((x, y) for y in range(max(0, offset), min(height, offset + other_height)) if walkable(x, y))
        elif direction in ('up', 'down'):
            y = 0 if direction == 'up' else height - 1
            seeds.update((x, y) for x in range(max(0, offset), min(width, offset + other_width)) if walkable(x, y))
    queue = deque(seeds)
    seen = set(seeds)
    while queue:
        x, y = queue.popleft()
        for a, b in ((x - 1, y), (x + 1, y), (x, y - 1), (x, y + 1)):
            if walkable(a, b) and (a, b) not in seen:
                seen.add((a, b))
                queue.append((a, b))
    return seen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--write-report', action='store_true')
    args = parser.parse_args()
    layouts, maps = load_maps()
    sources = defaultdict(set)
    errors = check_town_gifts(layouts, maps)
    checked = 0
    globals_text = (ROOT / 'data/brisk_static_legendaries.inc').read_text()
    macro = re.compile(r'brisk_static_legendary\s+(\w+),\s*SPECIES_(\w+),\s*\d+,\s*(\w+)')
    definitions = {label: (species, flag) for label, species, flag in macro.findall(globals_text)}
    for data in maps.values():
        if data['name'].endswith('_Frlg'):
            continue  # Bundled Kanto source maps are not Brisk acquisition routes.
        path = ROOT / 'data/maps' / data['name'] / 'scripts.inc'
        text = path.read_text() if path.exists() else ''
        definitions.update({label: (species, flag) for label, species, flag in macro.findall(text)})
    for data in maps.values():
        name = data['name']
        path = ROOT / 'data/maps' / name / 'scripts.inc'
        # Kanto uses Brisk's authored postgame scripts, not the imported plot.
        # Its explicit Brisk static objects still count as acquisition sources.
        text = path.read_text() if path.exists() and not name.endswith('_Frlg') else ''
        # Vanilla event battles and trainer/gift rewards, including ship rooms.
        for species in re.findall(r'\b(?:givemon|setwildbattle|seteventmon)\s+SPECIES_(\w+)', text):
            if family(species):
                if species in TOWN_GIFTS and name == TOWN_GIFTS[species][0]:
                    _, _, level, _, detail = TOWN_GIFTS[species]
                    sources[family(species)].add(f'{name} (gift, level {level}; {detail})')
                elif '_Gym' in name:
                    errors.append(f'{name}: legendary/mythical/Ultra Beast acquisition remains inside a Gym: {species}')
                elif name == 'OrangeCity' and species in ('GUZZLORD', 'NECROZMA'):
                    trainer = 'Tankerson' if species == 'GUZZLORD' else 'Hooded Figure'
                    sources[family(species)].add(f'OrangeCity (Kaizo only; {trainer} reward after victory, level 70)')
                else:
                    sources[family(species)].add(name + ' (scripted encounter/reward)')
        for obj in data.get('object_events', []):
            entry = definitions.get(obj.get('script',''))
            if not entry or not family(entry[0]):
                continue
            species, flag = entry
            if '_Gym' in name:
                errors.append(f'{name}: static legendary/mythical/Ultra Beast remains inside a Gym: {species}')
            expected_gfx = 'OBJ_EVENT_GFX_SPECIES(' + species + ')'
            if obj['graphics_id'] not in (expected_gfx, 'OBJ_EVENT_GFX_' + species):
                errors.append(f'{name}: {species} sprite disagrees with encounter script')
            # Route 117 deliberately uses temp visibility flags populated from
            # permanent caught flags after Brawly. Other objects use caught flags.
            if obj['flag'] != flag and not (name == 'Route117' and obj['flag'].startswith('FLAG_TEMP_')):
                errors.append(f'{name}: {species} visibility/caught flag mismatch')
            variants = [None, 'LAYOUT_SKY_PILLAR_TOP_CLEAN'] if name == 'SkyPillar_Top' else [None]
            for variant in variants:
                seen = reachable(data, layouts, maps, variant)
                width, height, blocks = grid(data, layouts, variant)
                x, y = obj['x'], obj['y']
                def compatible(a, b):
                    return (a, b) in seen and (obj['elevation'] == 0 or blocks[b * width + a] >> 12 in (0, obj['elevation']))
                if not compatible(x, y) or not any(compatible(a, b) for a, b in ((x-1,y),(x+1,y),(x,y-1),(x,y+1))):
                    errors.append(f'{name}: {species} has no reachable standing/interaction tile ({variant or data["layout"]})')
            sources[family(species)].add(f'{species}: {name} (static, {obj["x"]}, {obj["y"]})')
            checked += 1
    # Default always-visible Mirage Island supports Route 130's land table.
    wild = json.loads((ROOT / 'src/data/wild_encounters.json').read_text())
    for group in wild['wild_encounter_groups']:
        if not group.get('for_maps'):
            continue
        for entry in group.get('encounters', []):
            if entry['map'].endswith('_FRLG'):
                continue
            for species in re.findall(r'SPECIES_(\w+)', json.dumps(entry)):
                if family(species):
                    sources[family(species)].add(entry['map'] + ' (wild table)')
    # Runtime roamer selection and ordinary, trade-free evolution routes.
    assert 'TryAddRoamer(SPECIES_LATIAS, 40)' in (ROOT / 'src/roamer.c').read_text()
    sources['LATIAS'].add('Hoenn roamer after the postgame TV scene')
    evo = {
        'SILVALLY': ('TYPE_NULL', 'friendship level-up'),
        'COSMOEM': ('COSMOG', 'level 43'),
        'SOLGALEO': ('COSMOEM', 'level 53 outside night'),
        'LUNALA': ('COSMOEM', 'level 53 at night'),
        'NAGANADEL': ('POIPOLE', 'level 30'),
        'MELMETAL': ('MELTAN', 'level 55'),
        'URSHIFU': ('KUBFU', 'Scroll of Darkness / Scroll of Waters, Slateport stone seller'),
    }
    for species, (parent, method) in evo.items():
        if sources[parent]:
            sources[species].add(parent + ' evolution: ' + method)
    for species in LEGENDS:
        if not sources[species]:
            errors.append(species + ': no default acquisition source found')
    # Cresselia inherits its prior caught flag at Necrozma's old Route 126 position.
    locations = [(data['id'], obj) for data in maps.values() for obj in data.get('object_events', []) if obj.get('script') == 'BriskStatic_EventScript_CRESSELIA']
    if len(locations) != 1 or locations[0][0] != 'MAP_ROUTE126' or (locations[0][1]['x'], locations[0][1]['y']) != (41, 52):
        errors.append('Cresselia: expected only Route 126 at 41,52')
    if any(o.get('script') == 'BriskStatic_EventScript_GUZZLORD' for o in maps['MAP_METEOR_FALLS_B1F_2R']['object_events']):
        errors.append('Old Guzzlord encounter spot must stay empty')
    for species, destination in [('TAPU_FINI', 'MAP_ROUTE143'), ('TAPU_BULU', 'MAP_ROUTE145'), ('TAPU_KOKO', 'MAP_ROUTE146')]:
        matches = [(data['id'], obj) for data in maps.values() for obj in data.get('object_events', []) if obj.get('script') == 'BriskStatic_EventScript_' + species]
        if len(matches) != 1 or matches[0][0] != destination:
            errors.append(species + ': expected exactly one Orange Islands encounter')
    # Existing Mystic Ticket owners must not depend on a missing legacy flag.
    harbor = (ROOT / 'data/maps/LilycoveCity_Harbor/scripts.inc').read_text().split('LilycoveCity_Harbor_EventScript_GetMysticTicketState::')[1].split('LilycoveCity_Harbor_EventScript_GetFirstTimeShowingTicket::')[0]
    assert 'setflag FLAG_ENABLE_SHIP_NAVEL_ROCK' in harbor
    assert 'goto_if_unset FLAG_ENABLE_SHIP_NAVEL_ROCK' not in harbor
    if errors:
        raise SystemExit('\n'.join(errors))
    if args.write_report:
        lines = ['# Legendary acquisition routes', '',
                 'Default, unrandomized Brisk. Includes mythicals and Ultra Beasts. Story, badge, puzzle and HM requirements still apply. Evolution routes use Brisk methods, not the original games\' methods.', '',
                 'Tapu Fini moved from Seafloor Cavern to Route 143; Tapu Bulu from Route 123 to Route 145; Tapu Koko from New Mauville to Route 146. Their original permanent caught flags are retained.', '',
                 'The nine former Hoenn Gym Pokémon gifts are now outside the Gyms. Gym TMs, Norman’s Enigma Berry, and Kathleen’s battle stay in place. Existing saves record no independent redemption flag for these old gifts. An upgraded save with the species registered as caught will not receive another gift, even if it was obtained by trading; old randomized gifts may not be identifiable. On a new save, trades do not block the gift. Each new claim has a permanent flag; a failed delivery with both party and PC full can be retried.', '',
                 'The static-map checker verifies floor collision, access from map entrances, interaction elevation, matching sprites/flags, both Sky Pillar layouts, acquisition source coverage, and the Mystic Ticket ferry repair. Story-controlled native encounters retain their original scripts; this audit does not simulate every story/HM puzzle.', '',
                 '| Pokémon | Acquisition route |', '| --- | --- |']
        for species in LEGENDS:
            lines.append('| ' + species.replace('_', ' ').title() + ' | ' + '; '.join(sorted(sources[species])) + ' |')
        (ROOT / 'docs/brisk/legendary-locations.md').write_text('\n'.join(lines) + '\n')
    print(f'PASS: {checked} repeatable legendary/mythical/Ultra Beast objects have accessible tiles; {len(LEGENDS)} species have acquisition sources; three unique Orange Islands relocations; {len(TOWN_GIFTS)} gated former Gym gifts verified outside.')


if __name__ == '__main__':
    main()
