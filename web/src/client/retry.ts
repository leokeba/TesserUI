// A pause, and a request asked again while `wait` names a delay.
const sleep = (ms: number) => new Promise<void>((done) => setTimeout(done, ms));

export async function retry<T>(send: () => Promise<T>, wait: (r: T, attempt: number) => number | false, tries = 5): Promise<T> {
  for (let attempt = 0; ; attempt++) {
    const r = await send();
    const ms = attempt < tries - 1 && wait(r, attempt);
    if (ms === false) return r;
    await sleep(ms);
  }
}
