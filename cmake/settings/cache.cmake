# What the workflows keep in GitHub's cache, which has 10 GB for the whole repository and deletes what was not read for
# longest when it is full. All that is saved has a row here; the rows together stay below that limit. Guard:
# ActionsCacheRules.EachEntryHasItsRow. docs/development/COMMANDS.md, "GitHub's cache".
#
# scfa_cache_kind(<what each of its keys begins with>
#   WRITER <workflow>...      who saves it
#   MOST <MB>                 how large all entries of this kind may be together, as GitHub counts them, compressed
#   NEWEST_OF <expression>    a newer entry takes the place of those that begin with the same match: the older ones are
#                             deleted. Without it cache-downloads.yml keeps the one that the files of master name, or the
#                             name holds a version and GitHub deletes the entry when nobody has read it for a week)

# ---- What a build downloads ----
scfa_cache_kind(deps- WRITER cache-downloads.yml MOST 250)
scfa_cache_kind(windows-downloads- WRITER cache-downloads.yml MOST 1100)
scfa_cache_kind(gradle-caches- WRITER android-client.yml MOST 650)
scfa_cache_kind(android-gradle- WRITER android-client.yml MOST 150)
scfa_cache_kind(go- WRITER game-hosting.yml MOST 250) # steps.go.outputs.key: the system and the version of Go

# ---- Compiled code ----
# One entry for each job that takes it, from its last run on master that compiled enough. What ships and what plays
# recorded games compiles everything itself.
scfa_cache_kind(objects- WRITER linux-client.yml asan.yml android-client.yml MOST 1500 NEWEST_OF "^objects-[a-z]+-")
scfa_cache_kind(android-scfa-cache- WRITER android-client.yml MOST 150 NEWEST_OF "^android-scfa-cache-")
scfa_cache_kind(android-thinlto- WRITER android-client.yml MOST 250 NEWEST_OF "^android-thinlto-")

# ---- What the replay checks play ----
# An entry has all of the one before it and what came since, so its name ends with a count.
scfa_cache_kind(replays- WRITER parity-prewarm.yml MOST 3000 NEWEST_OF "^replays-[0-9]+-b[0-9]+-")
scfa_cache_kind(maps- WRITER parity-prewarm.yml MOST 2600 NEWEST_OF "^maps-[0-9]+-") # of two versions of the game
scfa_cache_kind(m28- WRITER parity-prewarm.yml MOST 50 NEWEST_OF "^m28-[0-9]+-")
scfa_cache_kind(index- WRITER parity-prewarm.yml MOST 50 NEWEST_OF "^index-[0-9]+-")
scfa_cache_kind(game- WRITER parity-prewarm.yml MOST 100)
scfa_cache_kind(retail- WRITER parity-prewarm.yml MOST 100)

# ---- For a comparison ----
scfa_cache_kind(client-size- WRITER linux-client.yml android-client.yml MOST 5 NEWEST_OF "^client-size-[a-z]+-[a-z0-9]+-")
