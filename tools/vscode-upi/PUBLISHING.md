# Publishing this extension (not done yet)

Nothing here has been published. Publishing needs accounts only the
project owner can create:

1. VS Code Marketplace: create a publisher at
   https://marketplace.visualstudio.com/manage (needs a Microsoft /
   Azure DevOps account), set `publisher` in `package.json` to that
   publisher id, create a Personal Access Token with Marketplace
   publish scope, then `npx @vscode/vsce publish`.
2. Open VSX (for VSCodium and friends): create an account at
   https://open-vsx.org, claim the namespace, then
   `npx ovsx publish upi-lang-0.1.0.vsix -p <token>`.

Until then, share the `.vsix` file directly; users install it with
**Extensions: Install from VSIX...**. Do not commit any token.
