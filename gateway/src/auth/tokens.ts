import { createHash, randomBytes } from "node:crypto";

import bcrypt from "bcryptjs";
import jwt from "jsonwebtoken";

// Passwords: bcrypt (slow on purpose, salted). Cost 10 is ~50-100 ms per
// hash on a laptop: expensive for brute force, fine for a login request.
const BCRYPT_COST = 10;

export const hashPassword = (password: string) => bcrypt.hash(password, BCRYPT_COST);
export const verifyPassword = (password: string, hash: string) => bcrypt.compare(password, hash);

export interface JwtClaims {
  sub: string;
  email: string;
}

export function signToken(claims: JwtClaims, secret: string, ttlSeconds: number): string {
  return jwt.sign(claims, secret, { algorithm: "HS256", expiresIn: ttlSeconds });
}

export function verifyToken(token: string, secret: string): JwtClaims | null {
  try {
    // Pin the algorithm: never let the token header choose it.
    const payload = jwt.verify(token, secret, { algorithms: ["HS256"] });
    if (typeof payload === "string" || typeof payload.sub !== "string") return null;
    return { sub: payload.sub, email: String(payload.email ?? "") };
  } catch {
    return null;
  }
}

// API keys: "ll_" + 32 random bytes (base64url). Unlike passwords they have
// 256 bits of entropy, so a fast SHA-256 is enough and makes the lookup an
// indexed equality match instead of a bcrypt scan over every key.
export function generateApiKey(): { key: string; prefix: string; hash: string } {
  const key = `ll_${randomBytes(32).toString("base64url")}`;
  return { key, prefix: key.slice(0, 10), hash: hashApiKey(key) };
}

export function hashApiKey(key: string): string {
  return createHash("sha256").update(key).digest("hex");
}
