// A request asked again while `wait` names a delay.
export async function retry<T>(send: () => Promise<T>, wait: (r: T, attempt: number) => number | false, tries = 5): Promise<T> {
  for (let attempt = 0; ; attempt++) {
    const r = await send();
    const ms = wait(r, attempt);
    if (ms === false || attempt === tries - 1) return r;
    await new Promise((done) => setTimeout(done, ms));
  }
}
