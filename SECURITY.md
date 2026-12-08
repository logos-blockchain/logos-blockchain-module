# Security Policy

The Logos Blockchain module runs a Logos Blockchain node inside a Logos app: it writes the node's config, which holds
the node's network key, starts and stops the node, and hands its blocks and wallet operations to the app.

## Supported Versions

We recommend using the most recent release.

## Reporting a Vulnerability

If you believe you have found a security vulnerability in the Logos Blockchain module, please **do not** report it
through a public GitHub issue, pull request, or Discord message.

Instead, report it privately by email to [**security@status.im**](mailto:security@status.im).

Please include enough detail for us to reproduce and assess the issue, for example:

- a description of the vulnerability and its potential impact, such as a way to read the node's keys, to crash the app
  that loads the module, or to make the module act on files it shouldn't
- the affected component, and the branch, commit, or release
- steps to reproduce, along with any proof-of-concept code or logs

We will get back to you once we have looked into your report.

This project is under active development.
We do not currently maintain a list of supported versions, nor do we commit to response or remediation timelines.

## Encrypting Your Report

Encrypting your report is optional, but encouraged if it contains sensitive details.
Use the PGP key in the [Logos Blockchain security policy](https://github.com/logos-blockchain/logos-blockchain/blob/master/SECURITY.md#encrypting-your-report),
and send the encrypted message to the same address.
