# Working on EliAnt's CarPlay Cluster Directions

Before proposing a tool or repeating an investigation, check the
[existing tools and recordings](dev/README.md), [README](README.md),
[engineering notes](docs/NOTES.md) and [development record](docs/DEVELOPMENT.md).
Follow those references to the actual scripts, tests, contributor attachments
and relevant history. Check the working tree and available local resources
before rebuilding anything. Earlier commits used `test-sticks/` at the root.

The project already has two vehicle recorders, a boot survey, a status stick,
bridge event logging and host recording stubs. Identify which data is missing
before proposing changes. Keep the inventory and development record current
when capabilities or evidence change.

v1.1.5 is released from main. Do new work on a branch off main. Keep experimental builds
separate from the installer. Preserve EliAnt's licence and contributor credits.
Distinguish host tests, emulation, QNX builds and vehicle observations.
No firmware edits, main merge, release, issue closure or public comments
without the maintainer's explicit direction.
