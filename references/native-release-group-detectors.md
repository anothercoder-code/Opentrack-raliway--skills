# Route release groups and detection equipment

Use `opentrack_edit_release_group_detectors` to preview or publish
replacement worksheets from a saved project. Bind the selected `.run`,
complete worksheet list and its DestInfo catalog to their source SHA-256 values.
Set `target_document` to the active worksheet. Provide `start_end_ids`
to select the route-start Ends. Omitting them processes all eligible route
signal starts in that worksheet. Every Route under each chosen start is
processed in saved order. Preview exposes all affected identities, including
unselected Routes that traverse a changed detector.

- `place_insulated_joints` sets the insulated joint flag on both the
  release boundary End and its local related half. If a Route contains no
  explicit group markers, the original command instead sets axle counters on
  both halves of the first End.
- `place_axle_counters` sets the axle-counter flag on the same halves
  and applies the same first-End fallback.
- `derive_from_detectors` groups each directional Route from its first
  End, keeping all intermediate Ends with an insulated joint or an axle
  counter on either the End or its `actualRelated` half. Its terminal
  End is always the final boundary. For a worksheet connector the native
  `actualRelated` lookup traverses the connector to the remote half.

The preview distinguishes the expanded group list produced by the original
menu method from the independently stored fragments. The default
`continuation_policy: native_menu_save` follows the observed original
source path. The menu recomputes the expanded primary array and the stock
encoder strips the remote entries from that array before writing the primary.
The separately owned remote fragment's groups survive unchanged. Choose
`continuation_policy: retain_derived` to save the expanded result in
both independently owned fragments, preserving those groups after reopening.
Local Routes produce the same result under either policy.

Set `preview_only: false` with a fresh `target_directory`
outside the source project to publish changed worksheets and the manifest.
An idempotent call reports `no_changes` without creating a directory.
The original .run remains bound to its input files. The manifest associates
each emitted worksheet with the original path for a reviewed relocation.

Original 1.7 function evidence

| Operation | Original path |
|---|---|
| Resolve selection and eligible route starts | OTDocument 0x49efa0, 0x49edb0, 0x49eea8. OTEndModel 0x4c2f44 and OTSignalModel 0x5d08ac |
| Set the two saved flags | OTRoute 0x5a716c and 0x5a706c. OTEndModel 0x4c19ac, 0x4c19c8 and encoder 0x4c7910 |
| Derive directional release groups | OTRoute 0x5a72d8 and 0x5a6244. OTEndModel actualRelated at 0x4c2190 |
| Split and reassemble persisted continuations | OTRoute 0x5a5874, 0x5a575c and 0x5a7538 |

The operation preserves physical topology, safety-unit memberships and
Route/Path/Itinerary identities. Use the current archived layouts supported by
the project reader, including reciprocal external worksheet connectors and a
single saved continuation per Route. GUI state and actual route release timing
are separate original-application acceptance checks.
