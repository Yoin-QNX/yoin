# Vehicle checker progress

- [x] Initialize the local repository, MIT licence and ignore private setup files.
- [x] Pin the QNX QPP reference catalog and COVESA comparison inputs.
- [x] Check reader paths, binary data types, units and vehicle layout against independent requirements.
- [x] Run the original and corrected readers through the checker. Save text, JSON and a readable comparison.
- [x] Build the read-only C client on the host and test its QPP file handling with controlled inputs.
  - Dec 12 passed 12 host tests including metadata round trips, invalid values and size checks.
- [x] Verify through a clean checkout.
  - Dec 12 downloaded fresh catalogs, built the host client, ran the README and codelab host steps, and reproduced identical report HTML. Chromium checks passed at 375, 768, 980 and 1280 pixels.
- [x] Boot QNX 8.0 in QEMU with KVM and run a qcc hello program.
  - Dec 13 used SDP 8.0.6 and the default `gcc_ntox86_64` variant. The [serial capture](evidence/target-info.txt) shows the guest version, private channel test, reader launch and KVM status.
- [ ] Verify the reader with a running QPP service and capture target evidence.
- [ ] Complete the codelab, submission text and video plan after the target run.
