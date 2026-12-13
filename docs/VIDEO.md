# After the Reply · recording guide

**The reply got 34× faster. Another thread waited 3.86 ms.**

Aim for 2 minutes 40 seconds. Use a clean terminal and a browser window with just the report. Hide account information and unrelated logos. Record your own narration without music. Upload to YouTube and check the link while signed out.

## Before recording

1. In Bash run `source ~/qnx800/qnxsdp-env.sh` and `make report`. Open `build/report.html`. Select **Reply first** in the **None** column. This is the published run used in the opening.
2. Prepare a terminal at the repository root with the SDP environment active. Set a readable font with room for the full summary grid.
3. Record a fresh `make test` run. Keep the guest's OS version, service names, measurements and final output visible. Trim build time. Say when switching between the saved capture and the new run. Use the live numbers on screen for the new run.

## 0:00–0:10 · The cost

Show the published report and the two single-caller cells.

> The reply got 34× faster. Another thread waited 3.86 ms. Every checksum passed. Would you have approved that change?

## 0:10–0:35 · The test

Show `make test`, QEMU boot output, `QNX afterreply 8.0.0`, both CPUs and the first pair of process IDs.

> Let's run it again on QNX 8 in QEMU. One process calculates a checksum. Another process times the reply and wakes a probe on the same CPU as the service. We've given the probe one millisecond to start running.

## 0:35–1:00 · The faster reply

Show the **none** rows for the first two services. Point to the verified CRCs and the late count.

> First the service calculates, then it replies. Now we switch those two lines of work. The caller gets a quick answer. QNX lets the receiving thread keep the caller's priority after replying. That puts the calculation ahead of our probe.

## 1:00–1:35 · The surprise

Show the **reset** table. Follow the service priority and misses at 29 and 30. Cut to the second sweep with the probe at 32.

> We lower the service priority to ten. That works with one caller. Now a second caller arrives while the service is busy. Watch the service priority climb. At thirty the running service ties our probe and keeps the CPU. Move the probe to thirty-two, and watch where the misses start.

## 1:35–2:00 · The fix

Show the worker row and the four-row grid. Point to the second reply time as well as the probe wait.

> A worker now calculates the same checksum at priority ten. The receiving thread can answer the next caller. Look at both waits. The checker verifies every checksum, and it can fail a build on a single late probe.

## 2:00–2:25 · Another binary

Show the SDK sample command in `scripts/demo.sh`, followed by the live `myname` rows and the validation message.

> Here's a server we didn't write. It's the unchanged program from the QNX name_attach manual. We give the checker its name and valid message bytes. The checker owns the timing, so the service needs no measurement code.

## 2:25–2:40 · Close

Reload the report produced by this run. Select neighboring reset cells and show the codelab link in the README.

> The next time a reply gets faster, check who had to wait. Run the codelab, then try your own QNX service with a budget that matters to your team.
