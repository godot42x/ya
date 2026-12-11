--- @module game.sign
-- A signpost: static, interactive. The plank warms while read and the
-- Dialogue entry carries its text.
local ScriptBase = require("engine.script_base")
local Script = ScriptBase:new()

Script.dialogueName = "Dialogue"
Script:properties({
    dialogueName = {
        type = "string",
        tooltip = "Game UI entry this sign talks through"
    }
})

local TINT_IDLE = Vec4.new(1.0, 1.0, 1.0, 1.0)
local TINT_READ = Vec4.new(1.0, 0.85, 0.45, 1.0)

local LINES = {
    "Tiny Town -- drawn with the tile brush, kept by the tilemap.",
    "Everything that stands still and has a name can be talked to.",
    "Two ways to wake the well: a charm from the stall, or glass from the locked cabinet.",
}

function Script:onInit()
    self.sprite = self.entity:getSprite2D()
end

function Script:onInteract()
    self.bRead = not self.bRead
    self.sprite.tint = self.bRead and TINT_READ or TINT_IDLE
    local dialogue = ui.get(self.dialogueName)
    if dialogue then
        dialogue:say(LINES)
    else
        log:warn("Sign: no Dialogue entry mounted")
    end
end

return Script
