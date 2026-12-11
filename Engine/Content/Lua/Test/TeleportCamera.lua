--- @module engine.test.teleport_camera
-- Test fixture: move the camera once, mid-run, so a temporal effect has to cope
-- with a view that no longer matches the picture it kept. The capture harness
-- sets updateFrame and position through propertyOverrides; nothing here is
-- content of an example project.
local ScriptBase = require("engine.script_base")
local Script = ScriptBase:new()

Script.updateFrame = 60
Script.position = { x = 0.0, y = 0.0, z = 0.0 }
Script:properties({
    updateFrame = {
        type = "int",
        tooltip = "1-based update on which the camera moves"
    },
    position = {
        type = "Vec3",
        tooltip = "Camera position after the move"
    }
})

function Script:onInit()
    self.updates = 0
end

function Script:onUpdate(dt)
    self.updates = self.updates + 1
    if self.updates == self.updateFrame then
        local transform = self.entity and self.entity:getTransform()
        if transform then
            transform:setPosition(self.position)
            local moved = transform:getPosition()
            log:info(string.format("[TaaTeleport] camera at %.2f, %.2f, %.2f on update %d",
                                   moved.x, moved.y, moved.z, self.updates))
        end
    end
end

return Script
