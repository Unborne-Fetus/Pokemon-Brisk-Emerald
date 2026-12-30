LavaridgeTown_PokemonCenter_1F_MapScripts::
	map_script MAP_SCRIPT_ON_TRANSITION, LavaridgeTown_PokemonCenter_1F_OnTransition
	map_script MAP_SCRIPT_ON_RESUME, CableClub_OnResume
	.byte 0

LavaridgeTown_PokemonCenter_1F_OnTransition:
	setrespawn HEAL_LOCATION_LAVARIDGE_TOWN
	call Common_EventScript_UpdateBrineyLocation
	end

LavaridgeTown_PokemonCenter_1F_EventScript_Nurse::
	setvar VAR_0x800B, LOCALID_LAVARIDGE_NURSE
	call Common_EventScript_PkmnCenterNurse
	waitmessage
	waitbuttonpress
	release
	end

LavaridgeTown_PokemonCenter_1F_EventScript_Youngster::
	msgbox LavaridgeTown_PokemonCenter_1F_Text_HotSpringCanInvigorate, MSGBOX_NPC
	end

LavaridgeTown_PokemonCenter_1F_EventScript_Woman::
	msgbox LavaridgeTown_PokemonCenter_1F_Text_TrainersPokemonSpendTimeTogether, MSGBOX_NPC
	end

LavaridgeTown_PokemonCenter_1F_EventScript_Gentleman::
	lock
	faceplayer
	goto_if_unset FLAG_RECEIVED_GO_GOGGLES, LavaridgeTown_PokemonCenter_1F_EventScript_GentlemanNormal
	checkitem ITEM_GO_GOGGLES
	goto_if_eq VAR_RESULT, TRUE, LavaridgeTown_PokemonCenter_1F_EventScript_GentlemanNormal
	checkpcitem ITEM_GO_GOGGLES
	goto_if_eq VAR_RESULT, TRUE, LavaridgeTown_PokemonCenter_1F_EventScript_GogglesStored
	msgbox LavaridgeTown_PokemonCenter_1F_Text_GogglesSpare, MSGBOX_DEFAULT
	giveitem ITEM_GO_GOGGLES
	release
	end

LavaridgeTown_PokemonCenter_1F_EventScript_GentlemanNormal::
	msgbox LavaridgeTown_PokemonCenter_1F_Text_TrainersShouldRestToo, MSGBOX_DEFAULT
	release
	end

LavaridgeTown_PokemonCenter_1F_EventScript_GogglesStored::
	msgbox LavaridgeTown_PokemonCenter_1F_Text_GogglesInPC, MSGBOX_DEFAULT
	release
	end

LavaridgeTown_PokemonCenter_1F_Text_GogglesSpare:
	.string "You lost your GO-GOGGLES?\p"
	.string "Hoho, here is the spare left for you.$"

LavaridgeTown_PokemonCenter_1F_Text_GogglesInPC:
	.string "Your GO-GOGGLES are stored in\n"
	.string "your PC. Withdraw them here.$"

LavaridgeTown_PokemonCenter_1F_Text_TrainersPokemonSpendTimeTogether:
	.string "I think POKéMON get closer to their\n"
	.string "TRAINERS if they spend time together.\p"
	.string "The longer the better.\n"
	.string "That's what I think.$"

LavaridgeTown_PokemonCenter_1F_Text_HotSpringCanInvigorate:
	.string "It's sort of magical how just sitting\n"
	.string "in a hot-spring pool can invigorate.\p"
	.string "I wish I could let my POKéMON\n"
	.string "soak, too.$"

LavaridgeTown_PokemonCenter_1F_Text_TrainersShouldRestToo:
	.string "Hohoho! Hey, kid, you can reach\n"
	.string "the hot springs from here.\p"
	.string "If POKéMON are getting rest, so too\n"
	.string "should their TRAINERS.$"

