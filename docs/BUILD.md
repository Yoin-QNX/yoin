# Vehicle checker progress

- [x] Initialize the local repository, MIT licence and ignore private setup files.
- [x] Pin the QNX QPP reference catalog and COVESA comparison inputs.
- [x] Check reader paths, binary data types, units and vehicle layout against independent requirements.
- [x] Run the original and corrected readers through the checker. Save text, JSON and a readable comparison.
- [x] Build the read-only C client on the host and test its QPP file handling with controlled inputs.
  - Dec 12 passed 12 host tests including metadata round trips, invalid values and size checks.
- [ ] Verify through a clean checkout.
- [ ] Boot QNX 8.0 in QEMU with KVM and run a qcc hello program.
- [ ] Verify the reader with a running QPP service and capture target evidence.
- [ ] Complete the codelab, submission text and video plan after the target run.
