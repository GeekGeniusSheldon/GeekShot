# hos-sync

The game's nn::os mutexes, condition variables, events, semaphores and reader/writer locks on host code
(`HOS_NATIVE_SYNC_FAST`, on by default; `=0` keeps `host/nn_os_sync.c`'s own objects). `host/nn_os_sync.c` calls it for
those five kinds through `host/nn_os_sync_native.h`; message queues, timers and multi-wait stay in that file.

## Main parts

- `table`: the objects (256 bytes each, in chunks never freed) and their lookup by guest address: a cache a thread over
  an ordered map; a mutex found by the number kept in its guest `MutexType`.
- `prim`: the five kinds, nn::os's rules one for one: a compare-and-swap where nothing waits, the object's own lock and
  condition variable where it does, the guest thread's virtual core given up for the sleep.
- `ffi`: what `host/nn_os_sync.c` calls; `hooks`: the host's side it calls back (virtual cores, `HOS_CHAIN`'s notes).

## Used by / uses

Used by the host (`host/nn_os_sync.c`, linked into the game). Uses `host-sys`.

## Tests

```
cargo test -p hos-sync
```

and the host's checks `host/native_sync_routes` (and, on Windows, `host/native_sync_bridge`) under `tests/test.py`.
See the crate's `src/lib.rs` for the whole design.
