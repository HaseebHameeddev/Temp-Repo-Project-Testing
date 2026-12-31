const { test, before, after } = require("node:test");
const assert = require("node:assert");
const { spawn } = require("node:child_process");
const path = require("node:path");

const URL = "http://127.0.0.1:3456";
let server, token;
const user = { username: "t" + Date.now(), password: "testpass123" };

const post = (route, body, auth) =>
    fetch(URL + route, {
        method: "POST",
        headers: {
            "Content-Type": "application/json",
            ...(auth && { Authorization: "Bearer " + auth })
        },
        body: JSON.stringify(body)
    });

before(async () => {
    server = spawn(process.execPath, ["server.js"], {
        cwd: path.join(__dirname, ".."),
        env: { ...process.env, PORT: "3456", JWT_SECRET: "test-only" },
        stdio: "inherit"
    });
    for (let i = 0; i < 50; i++) {
        try { await fetch(URL); return; }
        catch { await new Promise(r => setTimeout(r, 100)); }
    }
    throw new Error("Server start nahi hua");
});

after(() => server.kill());

test("home aur rooms", async () => {
    assert.strictEqual((await fetch(URL + "/")).status, 200);
    assert.strictEqual((await fetch(URL + "/api/rooms")).status, 200);
});

test("register", async () => {
    const res = await post("/api/register", user);
    assert.strictEqual(res.status, 201);
    token = (await res.json()).token;
});

test("login", async () => {
    assert.strictEqual((await post("/api/login", user)).status, 200);
    const bad = { ...user, password: "wrongpass1" };
    assert.strictEqual((await post("/api/login", bad)).status, 401);
});

test("messages", async () => {
    const bad = await fetch(URL + "/api/rooms/abc/messages");
    assert.strictEqual(bad.status, 400);
    const noToken = await post("/api/rooms/1/messages", { message: "hi" });
    assert.strictEqual(noToken.status, 401);
    const empty = await post("/api/rooms/1/messages", { message: "" }, token);
    assert.strictEqual(empty.status, 400);
});
