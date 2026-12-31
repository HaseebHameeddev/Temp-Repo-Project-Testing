# ChatCore Docker setup

These files define Docker images for the Node.js backend and the C core.

## Expected repository layout

- `backend/` — Node.js API, including `package.json` and `server.js`
- `D3/core.c` — C core source
- `Dockerfile` — backend image
- `docker/Dockerfile.core` — C core image
- `docker-compose.yml` — runs both services

## Compatibility checks before running

Confirm the backend uses the following environment variables:
- `CORE_HOST` and `CORE_PORT` for the TCP core connection (defaults may be used locally).
- `DB_PATH` for the SQLite database file.

The Express server must listen on all interfaces (`0.0.0.0` or the default host), not only `127.0.0.1`.

The C core must listen on `0.0.0.0:5555` inside its container. Its server should tolerate a health-check TCP connection that immediately closes. If it does not, replace the health check in `docker/Dockerfile.core` with a project-supported health check.

## Commands

From the repository root:

```bash
docker compose config
docker compose build
docker compose up -d
docker compose ps
curl -i http://localhost:3000/
docker compose logs
docker compose down
```

Do not use `docker compose down -v` unless you intentionally want to delete the named database volume.

This setup includes the backend and C core only. It does not add a frontend service because a frontend source directory was not established when these files were prepared.
