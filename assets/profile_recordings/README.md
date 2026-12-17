# The renderer's play profile, its recordings

One file a PC, what `assets/profiles/longshot_vk.profdata.xz` is made of: names of Longshot's own renderer functions, a
hash of each one's shape and how often its branches ran. No game code or data. What each was recorded on is in
[assets/profiles/README.md](../profiles/README.md).

Not edited by hand: `python -I scripts/pipeline_tour.py merge-profile <dir> --publish <name>` puts a PC's new recording in
place of its old one, makes the profile again of all of them and writes `SHA256SUMS`
([how to record](../../docs/dev/developing.md#record-the-renderers-play-profile)). After a file was deleted:
`merge-profile --remake`. No build reads this folder and no release carries it.
