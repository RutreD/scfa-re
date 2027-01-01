-- Engine hook (data/scfa, mounted by the engine at /scfa and registered as a hook directory): appended to FAF's
-- /lua/maui/effecthelpers.lua.
--
-- FAF's file starts with the profile's ui_scale, which is not what the sizes here are multiplied by where the engine
-- enlarges the interface (/scfa/modules/lua/ui/uiscale.lua).
if rawget(getfenv(1), 'SetPixelScaleFactor') then
    SetPixelScaleFactor(import('/lua/maui/layouthelpers.lua').GetPixelScaleFactor())
end
