<!-- Made by tools/docs/lua_api.py from the source and data/lua-api.json: run its `render`, don't edit. -->

# Lua: CameraImpl

1 function this engine adds or changes. [All of them](../lua-added.md) · [the reference](../README.md)

## CameraImpl:MoveToPosition

```lua
CameraImpl:MoveToPosition(
    Vector position,
    number seconds,
    number zoom,
    number heading,
    number pitch
)
```

*Interface · since 2026.12.006 · [source](../../../src/moho/render/camera/CameraImpl.cpp)*

Moves there and keeps the zoom, heading and pitch that aren't given. Engine addition.

What is nil or left out stays as it is.

**Arguments**

1. `Vector` **position**: the place to look at
2. `number` **seconds**: how long the move takes; 0 or left out: at once
3. `number` **zoom**: the new zoom
4. `number` **heading**: the new heading, in radians
5. `number` **pitch**: the new pitch, in radians
