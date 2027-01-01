version = 3
-- faf_re_gameend: a match that ends by itself (tools/scenarios/3p-gpgnet-native-mixed.yaml). Seton's Clutch terrain:
-- the scmap and save of faf_re_lockstep, hard-linked in as faf_re_gameend.scmap / faf_re_gameend_save.lua.
ScenarioInfo = {
    name = "FAF RE game end",
    description = "The map script takes the commanders of all armies but the first after two minutes.",
    type = 'skirmish',
    starts = true,
    preview = '',
    size = {1024, 1024},
    map = '/maps/faf_re_gameend/faf_re_gameend.scmap',
    save = '/maps/faf_re_gameend/faf_re_gameend_save.lua',
    script = '/maps/faf_re_gameend/faf_re_gameend_script.lua',
    norushradius = 70.000000,
    norushoffsetX_ARMY_1 = 15.000000,
    norushoffsetY_ARMY_1 = 40.000000,
    norushoffsetX_ARMY_2 = -10.000000,
    norushoffsetY_ARMY_2 = -40.000000,
    norushoffsetX_ARMY_3 = 10.000000,
    norushoffsetY_ARMY_3 = 30.000000,
    norushoffsetX_ARMY_4 = -12.000000,
    norushoffsetY_ARMY_4 = -38.000000,
    norushoffsetX_ARMY_5 = -40.000000,
    norushoffsetY_ARMY_5 = -15.000000,
    norushoffsetX_ARMY_6 = 40.000000,
    norushoffsetY_ARMY_6 = 10.000000,
    norushoffsetX_ARMY_7 = -10.000000,
    norushoffsetY_ARMY_7 = -10.000000,
    norushoffsetX_ARMY_8 = 20.000000,
    norushoffsetY_ARMY_8 = 15.000000,
    Configurations = {
        ['standard'] = {
            teams = {
                { name = 'FFA', armies = {'ARMY_1','ARMY_2','ARMY_3','ARMY_4','ARMY_5','ARMY_6','ARMY_7','ARMY_8',} },
            },
            customprops = {
                ['ExtraArmies'] = STRING( 'ARMY_9 NEUTRAL_CIVILIAN' ),
            },
        },
    }}
