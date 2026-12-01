// The room server for sm64-online (netplay/app/src/rooms.rs). The host's app opens a room and gets a
// short code with no address in it; the guest's app asks to join with the code; the host accepts or
// declines; then each app gets the other's addresses (public, from STUN, and on its home network) and
// a session number, and the two connect directly. Game traffic never comes here.
//
// Requests and answers are URL-encoded forms:
//   POST /rooms                 name, public, lan     -> code, owner
//   GET  /rooms/CODE/knock      ?owner=               -> join, name, public, lan (a guest), or nothing
//   POST /rooms/CODE/answer     owner, join, accept   -> nothing
//   POST /rooms/CODE/join       name, public, lan     -> join
//   GET  /rooms/CODE/join/JOIN                        -> status (waiting, declined or accepted: name,
//                                                        public, lan)
// 404 means no such room (or guest). One Durable Object per room, named by its code.

import { DurableObject } from "cloudflare:workers";

const ALPHABET = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
/** A room whose host hasn't asked for news (knock) in this long is closed. */
const HOST_SILENCE_MS = 30_000;
/** How often the host's knocks are saved, so a room survives its object being restarted. */
const SAVE_SEEN_MS = 10_000;
const MAX_NAME = 32;
const MAX_GUESTS = 8;
const ADDRESS = /^\d{1,3}(\.\d{1,3}){3}:\d{1,5}$/;

interface Env {
  ROOMS: DurableObjectNamespace<Room>;
}

interface Player {
  name: string;
  public: string;
  lan: string;
}

interface Guest extends Player {
  join: string;
  accept?: boolean;
}

interface Stored {
  owner: string;
  host: Player;
  /** The host's last knock. */
  seen: number;
  guests: Guest[];
}

function randomHex(bytes: number): string {
  return [...crypto.getRandomValues(new Uint8Array(bytes))].map((b) => b.toString(16).padStart(2, "0")).join("");
}

/** 40 random bits as 8 characters of Crockford's base32, like the app's room codes: K7QX-2M4P. */
function randomCode(): string {
  let value = 0n;
  for (const b of crypto.getRandomValues(new Uint8Array(5))) value = (value << 8n) | BigInt(b);
  let code = "";
  for (let i = 7; i >= 0; i--) code += ALPHABET[Number((value >> BigInt(5 * i)) & 31n)];
  return `${code.slice(0, 4)}-${code.slice(4)}`;
}

/** A code as people type it (any case, look-alikes, with or without the dash), or null. */
function canonical(text: string): string | null {
  const chars = text
    .toUpperCase()
    .replace(/[-\s]/g, "")
    .replace(/[IL]/g, "1")
    .replace(/O/g, "0");
  if (chars.length !== 8 || [...chars].some((c) => !ALPHABET.includes(c))) return null;
  return `${chars.slice(0, 4)}-${chars.slice(4)}`;
}

function player(form: URLSearchParams): Player | null {
  const name = (form.get("name") ?? "").trim().slice(0, MAX_NAME);
  const [pub, lan] = [form.get("public") ?? "", form.get("lan") ?? ""];
  return ADDRESS.test(pub) && ADDRESS.test(lan) ? { name, public: pub, lan } : null;
}

function form(values: Record<string, string> = {}): Response {
  return new Response(new URLSearchParams(values).toString(), { headers: { "content-type": "application/x-www-form-urlencoded" } });
}

const notFound = () => new Response("no such room\n", { status: 404 });
const bad = () => new Response("bad request\n", { status: 400 });

export class Room extends DurableObject<Env> {
  /** undefined until loaded from storage; null when there's no room. */
  private room: Stored | null | undefined;
  private savedSeen = 0;

  /** The room, closing it first if its host has gone quiet. */
  private async load(): Promise<Stored | null> {
    if (this.room === undefined) {
      this.room = (await this.ctx.storage.get<Stored>("room")) ?? null;
      this.savedSeen = this.room?.seen ?? 0;
    }
    if (this.room && Date.now() - this.room.seen > HOST_SILENCE_MS) {
      this.room = null;
      await this.ctx.storage.deleteAll();
    }
    return this.room;
  }

  private async save(room: Stored): Promise<void> {
    await this.ctx.storage.put("room", room);
    this.savedSeen = room.seen;
  }

  /** False if the code is taken. */
  async open(owner: string, host: Player): Promise<boolean> {
    if (await this.load()) return false;
    this.room = { owner, host, seen: Date.now(), guests: [] };
    await this.save(this.room);
    await this.ctx.storage.setAlarm(Date.now() + HOST_SILENCE_MS);
    return true;
  }

  /** The host's poll, which keeps the room open: the first guest it hasn't answered, if any. */
  async knock(owner: string): Promise<Guest | null | "gone"> {
    const room = await this.load();
    if (!room || room.owner !== owner) return "gone";
    room.seen = Date.now();
    if (room.seen - this.savedSeen >= SAVE_SEEN_MS) await this.save(room);
    return room.guests.find((g) => g.accept === undefined) ?? null;
  }

  async answer(owner: string, join: string, accept: boolean): Promise<boolean> {
    const room = await this.load();
    const guest = room?.owner === owner ? room.guests.find((g) => g.join === join) : undefined;
    if (!room || !guest) return false;
    guest.accept = accept;
    await this.save(room);
    return true;
  }

  async join(guest: Player): Promise<string | null> {
    const room = await this.load();
    if (!room || room.guests.length >= MAX_GUESTS) return null;
    const join = randomHex(8);
    room.guests.push({ ...guest, join });
    await this.save(room);
    return join;
  }

  async status(join: string): Promise<Record<string, string> | null> {
    const room = await this.load();
    const guest = room?.guests.find((g) => g.join === join);
    if (!room || !guest) return null;
    if (guest.accept === undefined) return { status: "waiting" };
    if (!guest.accept) return { status: "declined", name: room.host.name };
    return { status: "accepted", ...room.host };
  }

  /** Clears out a room whose host has gone quiet. */
  async alarm(): Promise<void> {
    if (await this.load()) await this.ctx.storage.setAlarm(Date.now() + HOST_SILENCE_MS);
  }
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const url = new URL(request.url);
    const [first, code, action, join] = url.pathname.split("/").filter(Boolean);
    if (first !== "rooms") return notFound();
    const post = request.method === "POST";
    const body = post ? new URLSearchParams(await request.text()) : url.searchParams;
    const room = (code: string) => env.ROOMS.get(env.ROOMS.idFromName(code));

    if (code === undefined) {
      const host = player(body);
      if (!post || !host) return bad();
      const owner = randomHex(16);
      for (let tries = 0; tries < 5; tries++) {
        const code = randomCode();
        if (await room(code).open(owner, host)) return form({ code, owner });
      }
      return new Response("no free code\n", { status: 503 });
    }

    const name = canonical(code);
    if (!name) return notFound();
    const stub = room(name);
    const owner = body.get("owner") ?? "";
    if (!post && action === "knock" && join === undefined) {
      const guest = await stub.knock(owner);
      if (guest === "gone") return notFound();
      return guest ? form({ join: guest.join, name: guest.name, public: guest.public, lan: guest.lan }) : form();
    }
    if (post && action === "answer" && join === undefined) {
      const ok = await stub.answer(owner, body.get("join") ?? "", body.get("accept") === "yes");
      return ok ? form() : notFound();
    }
    if (post && action === "join" && join === undefined) {
      const guest = player(body);
      if (!guest) return bad();
      const id = await stub.join(guest);
      return id ? form({ join: id }) : notFound();
    }
    if (!post && action === "join" && join !== undefined) {
      const status = await stub.status(join);
      return status ? form(status) : notFound();
    }
    return bad();
  },
};
