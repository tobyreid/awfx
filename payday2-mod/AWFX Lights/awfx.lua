-- AWFX Monitor Lights: drives the Alienware AW3418DW lights from PAYDAY 2.
--
-- The game's Lua can only do plain file I/O, so this writes one-line commands to the named
-- pipe served by "awfx serve" (see the awfx project). If awfx isn't running the mod does nothing.
--
-- A scene is an awfx command. What shows is, in order: a player override (downed, tased,
-- cuffed), the point-of-no-return timer, then the heist's base scene.

AWFX = AWFX or {
	pipe = "\\\\.\\pipe\\awfx",
	zones = "logo,front", -- which lights the game controls; add ",power" for the power button
	scenes = {
		menu    = "color 0064ff",                    -- PAYDAY blue
		loading = "color 0064ff --brightness 40",
		stealth = "color ffffff --brightness 60",    -- steady white while undetected
		control = "color ff7800",                    -- amber between assaults
		assault = "morph ff0000 0000ff --tempo 12",  -- police lights
		ponr    = "pulse ff0000",                    -- point of no return
		downed  = "morph ff0000 300000 --tempo 45",  -- slow red throb
		tased   = "morph 00a0ff ffffff --tempo 3",   -- fast blue/white flicker
		cuffed  = "color 8000ff",
		quit    = "color ff0000",                    -- left on the lights when the game closes
	},
	base = "loading",
	ponr = false,
	override = nil,
	current = nil,
}

function AWFX:send(command)
	local file = io.open(self.pipe, "r+b")
	if not file then
		if not self.warned then
			self.warned = true
			log("[AWFX] awfx serve is not running; monitor lights are not being driven")
		end
		return false
	end
	file:write(command .. " --zones " .. self.zones .. "\n")
	file:close()
	return true
end

function AWFX:refresh()
	local scene = self.override or (self.ponr and "ponr") or self.base
	if scene ~= self.current and self.scenes[scene] and self:send(self.scenes[scene]) then
		self.current = scene
	end
end

function AWFX:set_base(scene)
	self.base = scene
	self:refresh()
end

function AWFX:set_override(scene)
	self.override = scene
	self:refresh()
end

-- Clears an override only if it is still the one showing, so leaving one player state
-- after entering another (tased, then downed) doesn't cancel the newer one.
function AWFX:clear_override(scene)
	if self.override == scene then
		self:set_override(nil)
	end
end

local function post(class, name, id, fn)
	if class and class[name] then
		Hooks:PostHook(class, name, "awfx_" .. id, fn)
	end
end

local script = string.lower(RequiredScript or "")

if script == "lib/setups/menusetup" then
	AWFX:set_base("menu")

elseif script == "lib/setups/gamesetup" then
	AWFX:set_base("loading")

elseif script == "lib/setups/setup" then
	if Setup and Setup.quit then
		Hooks:PreHook(Setup, "quit", "awfx_quit", function()
			AWFX:send(AWFX.scenes.quit)
		end)
	end

elseif script == "lib/managers/group_ai_states/groupaistatebase" then
	post(GroupAIStateBase, "set_whisper_mode", "whisper", function(self, enabled)
		if enabled then
			AWFX:set_base("stealth")
		elseif AWFX.base ~= "assault" then
			AWFX:set_base("control")
		end
	end)

elseif script == "lib/managers/hud/hudassaultcorner" then
	post(HUDAssaultCorner, "_start_assault", "assault_start", function()
		AWFX:set_base("assault")
	end)
	post(HUDAssaultCorner, "_end_assault", "assault_end", function()
		AWFX:set_base("control")
	end)
	post(HUDAssaultCorner, "show_point_of_no_return_timer", "ponr_show", function()
		AWFX.ponr = true
		AWFX:refresh()
	end)
	post(HUDAssaultCorner, "hide_point_of_no_return_timer", "ponr_hide", function()
		AWFX.ponr = false
		AWFX:refresh()
	end)

elseif script == "lib/units/beings/player/states/playerbleedout" then
	post(PlayerBleedOut, "enter", "downed_enter", function() AWFX:set_override("downed") end)
	post(PlayerBleedOut, "exit", "downed_exit", function() AWFX:clear_override("downed") end)

elseif script == "lib/units/beings/player/states/playertased" then
	post(PlayerTased, "enter", "tased_enter", function() AWFX:set_override("tased") end)
	post(PlayerTased, "exit", "tased_exit", function() AWFX:clear_override("tased") end)

elseif script == "lib/units/beings/player/states/playerarrested" then
	post(PlayerArrested, "enter", "cuffed_enter", function() AWFX:set_override("cuffed") end)
	post(PlayerArrested, "exit", "cuffed_exit", function() AWFX:clear_override("cuffed") end)
end
