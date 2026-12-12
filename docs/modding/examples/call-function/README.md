# Call Function

A mod that calls one of the game's own functions: [sites.toml](sites.toml) names it by a signature in a `[[function]]`
row, and the script calls it with `call()`. The example of
[calling the game's functions](../../unsafe.md#calling-the-games-functions).

What it shows:

- a `[[function]]` row: how it is found, its arguments' registers and types, and its results (`returns`);
- `call(name, args)` of `longshot/hooks`, behind `hooks.call`: a Promise, a pointer argument given as bytes;
- that such a mod runs the game's code as it likes: the Mods tab asks the player to accept its warning, and the game
  finds its function at the next build (Restart to apply).

The signature is made up, so against a real game it says "not available for your game version". Its tests
([test/call.test.ts](test/call.test.ts)) stand in for the function (`game.sites.answer`, `game.sites.calls`):

```sh
Longshot.exe mod test docs/modding/examples/call-function
```
