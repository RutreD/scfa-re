# The rules and the words of a declaration

What a file `architecture.module` can say, and everything that is refused, with its cause and its cure. The checker writes this page from its own rules: `cmake -P tools/architecture-guard/Check.cmake page`. How a module joins: [Architecture guard: draw the border once](README.md).

In the texts, `{subject}` and `{object}` stand for what a finding names.

For a worked declaration, see [one batch of unit motion](EXAMPLE.md).

## Words

| Below | Word | What it says |
|---|---|---|
| module | `module` | The name of the module. It begins the declaration. |
| module | `duty` | What the module, or the layer or part above this line, is for: one sentence. |
| module | `layer` | A folder of parts. The first layer is the innermost. |
| module | `part` | A folder with files, in the folder of the layer above this line. Folders below it are not its own. |
| part | `use` | Another part whose public headers this part may include. It stands above this part. |
| layer | `use` | The same for each part of the layer. |
| layer | `parts` | `parts apart`: no part of this layer may use another one of it. |
| module | `file` | A file of the module that lies outside its parts, from the module's root. Its language is one that nobody reads. |
| part | `public` | A header of this part that parts with `use` for it may include. |
| part | `header` | A header from outside the module that this part may include, as its includes write it. |
| layer | `header` | The same for each part of the layer. |
| part | `extern` | Something outside the module that it declares itself, because no header does: a name with its namespaces, only the last one for what C sees; `asm`; or the words of a pragma for the linker, without space. |
| layer | `extern` | The same for each part of the layer. |
| part | `collects` | A folder. This part includes a public header of each part below it, and its code says the name of that header. |
| layer | `avoid` | Letters, digits or `_` that no name, text or include in the code of this layer may contain, large or small. Comments may. |

## Rules

### declaration-is-whole

The declaration says all it must, once, in words that somebody reads.

| Refused | Why | What to do |
|---|---|---|
| **nameless-module**: the first line that is no comment is not `module` and a name | Nobody can ask for this module by its name, so nobody notices when its check is gone. | Begin the declaration with `module <name>`. |
| **no-duty**: `{subject}` does not say what it is for | Whoever adds a file cannot tell where it belongs. | Write `duty <one sentence>` below it. If its duty is that of another part, join the two. |
| **unknown-word**: nobody reads the word `{object}` here | A misspelled word would permit or refuse nothing, and look as if it did. | Correct the word, or move it below the module, layer or part that it is for. |
| **wrong-value**: the word `{subject}` cannot have the value `{object}` here | A value that means nothing would look as if it were followed. | Write a value that the word takes, as the list of words shows it. |
| **said-twice**: `{subject} {object}` is said for the second time | When one of the two is changed, the other still permits what was taken away. | Delete one of the two. |
| **no-part**: the module `{subject}` has no layer and no part | It would be judged and pass, and no file of it be held to anything. | Declare its layers and parts, or delete the declaration. |
| **outside-its-layer**: the part `{subject}` does not lie in the folder of the layer above it, `{object}` | The folder of a file would no longer tell its layer. | Move the part below its own layer, or its files into the folder of the layer. |
| **empty-layer**: the layer `{subject}` has no part | It promises something that is not there. | Delete the layer until it has a part. |

### use-points-inwards

A part is permitted to use only what stands further inside.

| Refused | Why | What to do |
|---|---|---|
| **unknown-part**: `{subject}` names the part `{object}`, which the declaration does not have | The permission would hold for nothing. | Correct the name, or declare the part. |
| **outwards**: `{subject}` may not be permitted to use `{object}`, which stands further outside | The inner part could no longer be changed, tested or used without the outer one, and a circle becomes possible. | Turn the dependency round: the inner part owns the contract, and the outer one fulfils it. |
| **apart**: `{subject}` may not be permitted to use `{object}`: the parts of their layer stand apart | One of them could no longer be added, changed or taken away alone. | Move what both need into a part further inside. |

### permission-is-used

What the declaration permits or names is there and is used.

| Refused | Why | What to do |
|---|---|---|
| **unused**: `{subject}` is permitted `{object}` and does not use it | The next dependency on it would come in without anybody deciding it. | Delete the permission. |
| **absent**: `{subject}` names the file `{object}`, which is not there | The declaration would describe a module that does not exist. | Correct the name, or delete it. |
| **empty-part**: the part `{subject}` has no file | It promises something that is not there. | Delete the part until it has a file. |

### file-lies-in-a-part

Every file of a module lies in a part, or is named by `file` and says nothing in a language that is read.

| Refused | Why | What to do |
|---|---|---|
| **outside-the-parts**: `{subject}` lies in no part of the module `{object}` | No permission holds for it, so it could use anything and be used by anything. | Move it into the part whose duty it does. When it has a duty of its own, declare a part for its folder. |
| **module-in-a-module**: `{subject}` declares a module inside the module `{object}` | Two declarations would speak about the same files. | Move the inner module beside this one, or make it a part. |
| **link**: `{subject}` is a link in the file system | What it shows lies in another place, where the declaration does not reach. | Put the file itself there. |
| **unread-language**: nobody reads the language of `{subject}`, which lies in the part `{object}` | What the file uses would stay unseen. | Add a reader for its language. A file that uses no code is named by `file` and lies outside the parts. |
| **code-outside-the-parts**: `file` names `{subject}`, whose language is read | What the file uses belongs to no part, so no permission would be asked for it. | Move the file into the part whose duty it does, and take its name away here. |

### include-follows-its-direction

An include between parts follows the permissions of the declaration.

| Refused | Why | What to do |
|---|---|---|
| **forbidden-part**: `{subject}` includes a file of `{object}`, which it is not permitted to use | A dependency that nobody decided binds the two parts together, and in the wrong direction it makes the inner one depend on the outer. | Take the file out again. When the part needs something from further outside, let it own the contract, and the outer part fulfil it. When it needs a part further inside, declare `use` for that part. |
| **private-header**: `{subject}` includes `{object}`, which its part does not offer to others | The inside of a part could no longer be changed alone. | Include a public header of that part, or offer this one with `public` when it is meant for others. |
| **unreadable**: `{subject}` names the file that it includes by a macro or by `#include_next` | Nobody can read which part it reaches. | Write the path itself, behind `#include`. |
| **unclear**: `{subject}` may reach `{object}` by this include, and another file of the module fits it too | Which one is taken depends on the options of the compiler. | Write the path from the module's root. When another file's path still ends like it, rename or move one of the two. |
| **shortened**: `{subject}` includes `{object}`, which only a search path of the compiler can find | The path does not say which part it reaches. | Write the path from the module's root, with the letters as the file has them. |

### outside-header-is-declared

A header from outside the module is one that the part declares.

| Refused | Why | What to do |
|---|---|---|
| **undeclared-header**: `{subject}` includes `{object}` from outside the module without declaring it | A library, a system or another module becomes a need of this part without anybody deciding it. | Do without it, or reach it through a contract that an outer part fulfils. When the duty of this part needs it, declare `header` for it. |

### outside-code-comes-by-its-header

What a file declares by hand is its part's own, or of a part that it may use, or outside code that the module names.

| Refused | Why | What to do |
|---|---|---|
| **by-hand**: `{subject}` reaches `{object}` outside its files by a declaration of its own | The dependency comes in without anybody deciding it, and the compiler cannot compare the two sides. | Include the header that declares it. When none does and the duty of this part needs it, declare `extern` for it. |
| **other-part**: `{subject}` is declared here by hand, and the part `{object}` that defines it may not be used here | The dependency comes in past the includes that would show it, and `extern` permits only what lies outside the module. | Take the declaration out again. When the part needs something from further outside, let it own the contract, and the outer part fulfil it. When it needs a part further inside, declare `use` for that part. |
| **unnamed-link**: `{subject}` may reach code outside its files by `{object}`, and nobody can read what it reaches | Nobody could permit this one alone, so the next one would come in unseen. | Name in the code itself what it declares, without a macro. When this kind of line reaches nothing outside, teach it to the reader of the language, with a sample. |

### language-module-is-not-taken-in

No file takes in or begins a module of the C++ language, which this check cannot follow yet.

| Refused | Why | What to do |
|---|---|---|
| **language-module**: `{subject}` says `{object}`, and nobody here can read yet which files a module of the language comes from | What it takes in would reach past every rule on includes. | Take in a header by `#include`. To use such modules, teach the check first how a name leads to its files. |

### collection-holds-each-part

The part that collects others holds each of them.

| Refused | Why | What to do |
|---|---|---|
| **left-out**: `{subject}` collects the parts of its folder and does not name `{object}` | What the part holds never runs, and nothing else says so. | Include the header of the part in the collection, declare `use` for it, and add what it offers. |
| **nothing-to-collect**: `{subject}` collects the parts below `{object}`, and there are none | A collection of nothing looks as if everything were in it. | Correct the folder, or delete the word. |

### layer-avoids-foreign-words

The code of a layer does not say the words that the layer avoids.

| Refused | Why | What to do |
|---|---|---|
| **foreign-word**: a file of the layer `{subject}` says `{object}`, a word that the layer avoids | The layer would know something that belongs further outside, and could not be used without it. | Let the outer layer hand it in: as a value, or in the declaration that the program reads. |
