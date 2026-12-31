# pgBackRest <br/> Security Policy

## Reporting a Vulnerability

Please do not report security vulnerabilities in public issues.

Report vulnerabilities privately on GitHub using [Report a vulnerability](https://github.com/pgbackrest/pgbackrest/security/advisories/new) or by email to [security@pgbackrest.org](mailto:security@pgbackrest.org).

Please provide as much information as possible, including the pgBackRest version, the configuration, steps to reproduce, and the impact.

## Repository Access

Users with write access to a repository are trusted. Write access allows backups to be deleted or modified and should be limited to the users that run pgBackRest. Read access to an unencrypted repository exposes all the data in the backups.

Problems caused by modified repository files, such as crashes or incorrect results, are fixed as bugs but are not treated as vulnerabilities.

Repository encryption is recommended. In addition to protecting the data from being read, encryption makes it very difficult to modify backups without the change being detected.

## Repository Credentials

Services and commands that provide temporary credentials for repository storage are trusted. These include cloud metadata services, token services, and the command set with `repo-s3-process-cmd`. Anyone who controls one of these or can intercept plaintext HTTP requests to a metadata service can already read the credentials and access the repository.

Crashes or errors caused by a response from one of these services or commands are fixed as bugs but are not treated as vulnerabilities.

## Remote Hosts

The host running a pgBackRest command (the client) uses TLS or SSH to authenticate the repository and PostgreSQL hosts it connects to (the servers). A server can stop a command at any time by closing the connection.

Crashes or errors that an authenticated server causes in a client are fixed as bugs but are not treated as vulnerabilities.

Problems that can be caused without authentication are treated as vulnerabilities. This also applies to problems that allow a client or server to execute code on another host or to access data it is not authorized for.
