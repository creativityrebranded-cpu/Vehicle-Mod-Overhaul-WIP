Scriptname FVO_FollowerCmd extends Quest
{Runs one follower command the FVO plugin asks for, through the game's own follower system (SQ_Followers).
 The plugin fills alias 0 (the person) and alias 1 (a spot), then sets the FVO_FollowerCmd global to the command:
 1 recruit, 2 release, 3 wait at the spot, 4 follow, 5 attack alias 1, 6 stand down. The global is set back to 0 when done.}

Event OnInit()
	StartTimer(1.0, 1)
EndEvent

Event OnTimer(int aiTimerID)
	GlobalVariable cmd = Game.GetFormFromFile(0x00000D02, "FVO_NPCPilots.esm") as GlobalVariable
	if cmd && cmd.GetValueInt() != 0
		Run(cmd.GetValueInt())
		cmd.SetValueInt(0)
	endif
	StartTimer(0.5, 1)
EndEvent

Function Run(int op)
	SQ_FollowersScript followers = Game.GetFormFromFile(0x0000D773, "Starfield.esm") as SQ_FollowersScript
	Actor who = (GetAlias(0) as ReferenceAlias).GetActorReference()
	if followers && who
		if op == 1
			followers.SetRoleActive(who)
			followers.CommandFollow(who)
		elseif op == 2
			followers.SetRoleInactive(who)
		elseif op == 3
			followers.CommandWait(who, (GetAlias(1) as ReferenceAlias).GetReference())
		elseif op == 4
			followers.CommandFollow(who)
		elseif op == 5
			; the game makes a recruited follower peaceful (aggression 0); lend it for this fight
			Actor foe = (GetAlias(1) as ReferenceAlias).GetActorReference()
			if foe
				who.SetValue(Game.GetAggressionAV(), 1.0)
				GlobalVariable answer = Game.GetFormFromFile(0x00000D03, "FVO_NPCPilots.esm") as GlobalVariable
				if who.StartCombat(foe, true)
					answer.SetValueInt(1)
				else
					answer.SetValueInt(2)
				endif
			endif
		elseif op == 6
			who.SetValue(Game.GetAggressionAV(), 0.0)
			who.StopCombat()
		endif
	endif
EndFunction
