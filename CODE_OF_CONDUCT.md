English | [한국어](docs/ko/code-of-conduct.md) | [日本語](docs/ja/code-of-conduct.md)

# Code of conduct

These rules hold for issues, pull requests, reviews and every other place of this project.

## People

- Be respectful. Criticize the code, not the person who wrote it.
- Harassment, insults, discrimination and publishing somebody's private data are not accepted.
- Everybody was new once. Answer a beginner's question, or leave it to somebody else.
- Say it when you do not know something, and correct yourself when you were wrong.

## Coding agents

You may use coding agents. The responsibility stays with you.

1. **A person reviews before the pull request.** Read the whole change yourself before you open the pull request. You must be able to explain every
   line without asking the agent. A change that no person has read is closed without a review.
2. **A person reviews before the merge.** Nothing is merged until a person has reviewed it. The approval of an agent does not count.
3. **Agents do not act on their own.** An agent does not open issues or pull requests, write comments or merge unless a person has read exactly this
   text or change and decided to send it.
4. **Say where an agent helped.** Name the agent in the pull request and say what it did: code, tests, text or translation.
5. **Report only what really ran.** Test results and measurements come from real runs. Name the GPU and the driver, and say what you did not run. Never
   change a test or a stored result only to make it pass.
6. **Speak for yourself.** Answer the questions of a review yourself. You may use a tool to translate. Do not paste the output of an agent that you
   have not checked.
7. **Keep it small.** One pull request has one purpose and a size that a person can review. Do not send many automatic changes at once.
8. **Respect the rights of others.** Do not submit code whose license does not allow it, also if an agent wrote it down from memory. The denoiser has
   stricter rules: read [its brief](docs/agents/denoiser-brief.md) first.
9. **Protect data.** Keep passwords, keys, private paths and other people's data out of prompts, logs, commits and pictures.

Let your agent read [AGENTS.md](AGENTS.md) before it works. It explains how to build and test, and which promises of compatibility a change has to keep.

## If somebody breaks the rules

Tell the maintainer in an issue. If it should not be public, use [GitHub's report function](https://docs.github.com/en/communities/maintaining-your-safety-on-github/reporting-abuse-or-spam).
The maintainer can edit or remove contributions, close pull requests and block accounts, depending on how serious it is.
