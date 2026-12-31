# ChatCore — Sprint 2 API

This folder contains the **API part** of ChatCore Sprint 2. It follows the proposal's stack: Node.js + Express, PostgreSQL, and a backend that sits between the React browser and the C OS core.

## What is included for the API rubric (4 marks)

- **Authentication:** `POST /api/auth/login` issues a signed JWT; protected routes require `Authorization: Bearer <token>`.
- **Input validation:** Zod validates login fields and room IDs before route logic runs.
- **Correct status codes:** 200, 400, 401, 403, 404, 409 and 500 are used for the corresponding outcomes.
- **Consistent JSON errors:** every API error uses `{ "success": false, "error": { "code": "...", "message": "...", "details": [] } }`.
- Basic protection: Helmet headers, JSON body-size limit, CORS allow-list and rate limiting.
- Tests: validation, missing authentication and 404 response tests.

## Project structure

```text
chatcore-api/
├── src/
│   ├── config/db.js
│   ├── middleware/
│   │   ├── auth.js
│   │   ├── errorHandler.js
│   │   └── validate.js
│   ├── routes/
│   │   ├── auth.js
│   │   └── rooms.js
│   ├── utils/apiError.js
│   ├── app.js
│   └── server.js
├── tests/validation.test.js
├── .env.example
├── .gitignore
└── package.json
```

## Requirements

- Node.js 18 or newer
- PostgreSQL
- A `users` table containing `id`, `email`, `display_name`, `password_hash`
- A `rooms` table containing `id`, `name`, `description`
- A `room_members` table containing `room_id`, `user_id`
- A `messages` table containing `id`, `room_id`, `sender_id`, `body`, `sequence_number`, `created_at`

The database schema is owned/coordinated with the Database part of Sprint 2. Keep column and table names aligned with your teammate's migration before merging.

## Run locally (Windows PowerShell / VS Code terminal)

1. Open this `chatcore-api` folder in VS Code.
2. Install dependencies:

   ```bash
   npm install
   ```

3. Copy `.env.example` and name the copy `.env`.
4. Edit `.env`:
   - Put your PostgreSQL connection string in `DATABASE_URL`.
   - Set `JWT_SECRET` to a random secret of 32+ characters.
   - Keep `CLIENT_ORIGIN=http://localhost:5173` for the Vite frontend unless your team uses another port.
5. Start PostgreSQL and make sure the required tables exist.
6. Start the API:

   ```bash
   npm run dev
   ```

7. Open `http://localhost:3000/health`. Expected result:

   ```json
   {
     "success": true,
     "data": {
       "status": "ok",
       "service": "ChatCore API"
     }
   }
   ```

## API endpoints

| Method | Endpoint | Authentication | Purpose |
|---|---|---|---|
| GET | `/health` | No | Check API is running |
| POST | `/api/auth/login` | No | Validate credentials and return JWT |
| GET | `/api/auth/me` | Bearer token | Return the signed-in user's profile |
| GET | `/api/rooms` | Bearer token | List rooms the user belongs to |
| GET | `/api/rooms/:roomId/messages` | Bearer token | Read room history in sequence order |

### Login request

```json
{
  "email": "student@example.com",
  "password": "yourPassword123"
}
```

Successful response: `200 OK`

```json
{
  "success": true,
  "data": {
    "token": "<JWT_TOKEN>",
    "tokenType": "Bearer",
    "expiresIn": "1h",
    "user": {
      "id": "user-id",
      "email": "student@example.com",
      "displayName": "Student"
    }
  }
}
```

Invalid input: `400 Bad Request`. Wrong credentials: `401 Unauthorized`.

### Calling a protected endpoint

Add this HTTP header:

```text
Authorization: Bearer <JWT_TOKEN>
```

Missing or invalid token returns `401 Unauthorized`. A user who is not a member of the requested room receives `403 Forbidden`.

## Run tests

```bash
npm test
```

Tests for validation and error responses do not need a working database. A successful login and room query do need PostgreSQL and the matching schema.

## Postman

A ready-to-import collection is provided in `ChatCore_API.postman_collection.json`. Import it in Postman, set the `baseUrl` variable to `http://localhost:3000`, and set `token` after login.

## Important integration note

The proposal says the browser talks to the backend, and the backend talks to the C core; the browser must not connect directly to the core. This API folder provides the REST/authentication layer and room-history reads. The live WebSocket-to-core bridge is a separate backend-to-core task and is **not claimed as complete** in this API-only folder.
