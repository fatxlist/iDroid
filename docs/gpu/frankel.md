# Pixel 10 performance checks

The target is the iPhone guest on the base Pixel 10, using the system PowerVR
driver without root. The upstream references below refer to
[tiann/iDroid](https://github.com/tiann/iDroid/pulls). The comparison used
`10075dd9` upstream and `7716e8ff` in this fork.

## Two independent frame timing experiments

Keep one experiment off while measuring the other. Run the same guest build
at the same display refresh setting. Repeat after warming the pipeline cache.
Watch for stale frames when returning from the background and for colour or
ordering errors during video playback.

- [Variable blur](../../gpu/README.md#pixel-10-variable-blur-comparison)
  controls the two additional Core Animation flags from #2559. They had
  been reverted locally in `505ccec`.
- [Earlier presentation](https://github.com/tiann/iDroid/pull/3186) was
  measured upstream on a Pixel 10 Pro. The base Pixel 10 needs its own
  measurements. Use a matching host and reims-vgpu library from the same
  build. Add the following two lines to the app's `files/gpu-host.args`,
  preserving any other lines, and restart the guest.

```text
--env
IDROID_PRESENT_AT_COMMIT=1
```

The device can queue a window copy after the surface writers enter the
same Vulkan queue. Video writers still wait for completion. When the GPU
declines a picture the panel waits for the producer event. Release follows
the actual copy. Remove the two lines and restart to restore normal pacing.
Compare `gpu/perf/app-drag.sh`, `gpu/perf/app-drag.sh widgets` and
`gpu/perf/app-drag.sh library` separately. Use the same logging flags in
both builds.

## Backport decisions

| Area | Decision |
| --- | --- |
| Memoryless attachments | Use #2820, which includes the work from #2673, with the fork's scissor bounds. Keep full coverage when interrupted. |
| GPU scheduling | #2648 and #3154 update affinity and ADPF membership. Keep the existing guest hint session (#2618) and immediate thread placement. |
| Frame delivery | #2674 removes default verbose logs. #2675 contributes adaptive drag pacing and the native panel guard. #3156 targets one waiter within the existing flat list. |
| Allocation | #2688 covers the GPU argument storage in #2900 and indexes IOSurfaces. #3104, #3111 and #3114 reduce allocation overhead and return unused units. |
| CPU and memory | #2667, #2669, #2670 and #2671 cover audio, input, locks and CPU placement. #2915 limits early extension eviction while preserving the 12% and 6% memory thresholds. |
| Remaining fixes | #2665, #2666, #2668 and #2719 cover IPC, local storage, idle GPU sockets and descriptor replacement. |
| Already present | #2397, #2400, #2447, #2448, #2449, #2486, #2716, #2717 and #2723. |

## Candidates requiring separate validation

- #3171 and #3173 conflict with the pinned texture and coherence sources.
  Validate transient memory support and shared CPU writes before changing
  the PowerVR path. #3106 overlaps the fork's surface and queue bookkeeping.
- #2856 changes thread startup, termination and socket accounting. Test the
  interaction with the fork's fast syscall path separately. #3139 depends
  on a different app cache key and needs a cold-start comparison.
- OneiOS uses a different display stack. Its send-time acknowledgement
  would change the surface lifetime here. The iTensor YCbCr memo uses
  sampled data and a different texture layout. Neither a sample nor a
  previous frame establishes that both planes are unchanged.
- The reported sparse binding limit in asoft-ios-android concerns KGSL.
  Check PowerVR allocation failures and readback traces before changing
  bind sizes or adding a staging copy. The app does not manage unrelated
  Android processes through ADB.
