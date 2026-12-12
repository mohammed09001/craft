# Master Mold performance campaign (step 096)

- started 2026-12-07T20:47:49; machine: Intel(R) Core(TM) i7-8550U CPU @ 1.80GHz; 8 logical processors; 16,281 MiB RAM; runs per case and build: 10
- baseline: `D:\CraftNative\build\bench-base\windows-release\master_campaign_case.exe`
- final: `D:\CraftNative\build\windows-release\master_campaign_case.exe`

Wall, CPU and memory are `P50 / P95` over the samples of that outcome class; `n` is the sample count; `cv` the coefficient of variation of the wall time.

| case | build | outcome | n | wall ms | cv % | process CPU s | peak working set MiB | peak private MiB | threads peak | kernel calls | Booleans | GPU dedicated max B | GPU engine max % (counter reads) | input hash |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| box | baseline | success (success) | 10 | 60 / 84 | 17.3 | 0.14 / 0.19 | 8.7 / 8.8 | 3.4 / 3.9 | 5 | -1 | -1 | 0 | 0 (11) | 37bc6ec9d2fe5703 |
| box | final | success (success) | 10 | 85 / 91 | 5.0 | 0.19 / 0.25 | 9.6 / 9.9 | 3.9 / 4.0 | 5 | 61 | 24 | 0 | 0 (20) | 37bc6ec9d2fe5703 |
| frustum-turned | baseline | success (success) | 10 | 137 / 168 | 9.7 | 0.28 / 0.36 | 9.5 / 9.6 | 4.2 / 4.6 | 5 | -1 | -1 | 0 | 0 (20) | a83c210152288d05 |
| frustum-turned | final | success (success) | 10 | 151 / 164 | 5.5 | 0.30 / 0.33 | 10.2 / 10.5 | 4.2 / 4.6 | 5 | 64 | 25 | 0 | 0 (20) | a83c210152288d05 |
| frustum-12k | baseline | success (success) | 10 | 2958 / 3348 | 4.5 | 5.01 / 5.75 | 42.0 / 42.1 | 36.9 / 36.9 | 5 | -1 | -1 | 0 | 0 (193) | d6663b5e2ecfdc02 |
| frustum-12k | final | success (success) | 10 | 2237 / 2341 | 3.1 | 3.78 / 4.03 | 42.7 / 43.0 | 36.8 / 37.1 | 5 | 74 | 30 | 0 | 0 (148) | d6663b5e2ecfdc02 |
| spool | baseline | success (success) | 10 | 408 / 448 | 4.1 | 0.74 / 0.77 | 10.4 / 10.7 | 5.3 / 5.7 | 5 | -1 | -1 | 0 | 0 (37) | 99569bd8fa9f3fb3 |
| spool | final | success (success) | 10 | 210 / 226 | 4.7 | 0.40 / 0.47 | 11.2 / 11.3 | 5.1 / 5.6 | 5 | 61 | 24 | 0 | 0 (21) | 99569bd8fa9f3fb3 |
| wavy-plate | baseline | success (success) | 10 | 3609 / 4517 | 9.3 | 6.14 / 7.88 | 36.3 / 36.4 | 31.0 / 31.2 | 6 | -1 | -1 | 0 | 0 (233) | 7b1ed1ccedc9f79b |
| wavy-plate | final | success (success) | 10 | 2468 / 2984 | 6.5 | 6.53 / 7.83 | 87.2 / 94.8 | 86.1 / 91.3 | 8 | 165 | 70 | 0 | 0 (159) | 7b1ed1ccedc9f79b |
| knife-edge-lens | baseline | success (success) | 10 | 50466 / 51963 | 3.1 | 143.53 / 147.98 | 348.2 / 348.5 | 346.5 / 347.1 | 13 | -1 | -1 | 0 | 0 (2756) | 60cbd8f6f5700c3c |
| knife-edge-lens | final | success (success) | 10 | 67419 / 69009 | 1.4 | 187.92 / 194.41 | 866.1 / 901.0 | 883.3 / 930.8 | 13 | 19296 | 242 | 0 | 0 (3747) | 60cbd8f6f5700c3c |
| block-three-piece | baseline | refusal (refusal:no_feasible_plan/search_exhausted) | 10 | 6451 / 6955 | 3.7 | 11.16 / 11.86 | 39.3 / 39.7 | 34.3 / 34.8 | 5 | -1 | -1 | 0 | 0 (394) | 05c12f66c66b1e59 |
| block-three-piece | final | success (success) | 10 | 5818 / 6555 | 6.3 | 12.26 / 13.83 | 44.4 / 44.5 | 39.1 / 39.2 | 8 | 4250 | 253 | 0 | 0 (355) | 05c12f66c66b1e59 |
| cup-refusal | baseline | refusal (refusal:construction_failure/no_inlet) | 10 | 8033 / 8325 | 2.7 | 13.69 / 14.31 | 36.0 / 36.3 | 31.1 / 31.4 | 5 | -1 | -1 | 0 | 0 (489) | 65eddf5f8ef2cc4b |
| cup-refusal | final | refusal (refusal:construction_failure/no_inlet) | 10 | 1106 / 1168 | 3.1 | 3.95 / 4.14 | 40.0 / 40.1 | 34.6 / 34.6 | 8 | 6 | 0 | 0 | 0 (71) | 65eddf5f8ef2cc4b |
| block-timeout | final | timeout (timeout) | 10 | 1009 / 1079 | 2.6 | 3.91 / 4.12 | 44.4 / 44.4 | 39.1 / 39.2 | 8 | 0 | 0 | 0 | 0 (69) | 05c12f66c66b1e59 |

## Stage times (ms from the start of the plan, P50 of the successful runs)

- box, baseline: analyzing_geometry 0; searching_release_axes 0; choosing_seam 1; building_working_halves 1; inverting_masters 11; verifying_release 17; finalizing 32
- box, final: analyzing_geometry 0; searching_release_axes 0; choosing_seam 1; building_working_halves 1; inverting_masters 15; verifying_release 24; finalizing 42
- frustum-turned, baseline: analyzing_geometry 0; searching_release_axes 1; choosing_seam 3; building_working_halves 4; inverting_masters 52; verifying_release 58; finalizing 92
- frustum-turned, final: analyzing_geometry 0; searching_release_axes 4; choosing_seam 5; building_working_halves 6; inverting_masters 37; verifying_release 45; finalizing 70
- frustum-12k, baseline: analyzing_geometry 1; searching_release_axes 66; choosing_seam 204; building_working_halves 229; inverting_masters 1281; verifying_release 1345; finalizing 2110
- frustum-12k, final: analyzing_geometry 1; searching_release_axes 182; choosing_seam 209; building_working_halves 269; inverting_masters 389; verifying_release 465; finalizing 1302
- spool, baseline: analyzing_geometry 0; searching_release_axes 2; choosing_seam 9; building_working_halves 11; inverting_masters 262; verifying_release 270; finalizing 332
- spool, final: analyzing_geometry 0; searching_release_axes 8; choosing_seam 11; building_working_halves 16; inverting_masters 35; verifying_release 46; finalizing 109
- wavy-plate, baseline: analyzing_geometry 0; searching_release_axes 9; choosing_seam 46; building_working_halves 2544; inverting_masters 2677; verifying_release 2738; finalizing 3270
- wavy-plate, final: analyzing_geometry 0; searching_release_axes 19; choosing_seam 27; building_working_halves 594; inverting_masters 796; verifying_release 886; finalizing 1411; verifying_release 1667; finalizing 2346
- knife-edge-lens, baseline: analyzing_geometry 0; searching_release_axes 9; choosing_seam 44; building_working_halves 5873; choosing_seam 8378; building_working_halves 12708; choosing_seam 15248; building_working_halves 19436; inverting_masters 22079; verifying_release 22676; finalizing 45115
- knife-edge-lens, final: analyzing_geometry 0; searching_release_axes 18; choosing_seam 31; building_working_halves 1524; choosing_seam 3986; building_working_halves 5342; choosing_seam 8115; building_working_halves 9549; choosing_seam 12579; building_working_halves 14031; inverting_masters 17066; verifying_release 17873; finalizing 52746; verifying_release 56924; finalizing 66274
- block-three-piece, final: analyzing_geometry 0; searching_release_axes 3; choosing_seam 4; building_working_halves 5257; inverting_masters 5562; verifying_release 5625; finalizing 5720

## Baseline against final (P50 of the successful runs)

| case | wall ms | process CPU s | peak working set MiB | peak private MiB | same input |
|---|---|---|---|---|---|
| box | 60 -> 85 (+41 %) | 0.14 -> 0.19 (+34 %) | 8.7 -> 9.6 | 3.4 -> 3.9 | yes |
| frustum-turned | 137 -> 151 (+11 %) | 0.28 -> 0.30 (+6 %) | 9.5 -> 10.2 | 4.2 -> 4.2 | yes |
| frustum-12k | 2958 -> 2237 (-24 %) | 5.01 -> 3.78 (-24 %) | 42.0 -> 42.7 | 36.9 -> 36.8 | yes |
| spool | 408 -> 210 (-49 %) | 0.74 -> 0.40 (-46 %) | 10.4 -> 11.2 | 5.3 -> 5.1 | yes |
| wavy-plate | 3609 -> 2468 (-32 %) | 6.14 -> 6.53 (+6 %) | 36.3 -> 87.2 | 31.0 -> 86.1 | yes |
| knife-edge-lens | 50466 -> 67419 (+34 %) | 143.53 -> 187.92 (+31 %) | 348.2 -> 866.1 | 346.5 -> 883.3 | yes |
