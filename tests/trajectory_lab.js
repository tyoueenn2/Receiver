// Runs synchronously in the built page before the first animation frame.
function check(condition, name) {
    if (!condition) throw new Error(name);
}

function mouse(a, b) {
    const rect = arena.getBoundingClientRect();
    arena.dispatchEvent(new PointerEvent('pointermove', {
        isPrimary: true, pointerType: 'mouse', buttons: 0,
        clientX: rect.left + a * rect.width / 900,
        clientY: rect.top + b * rect.height / 490
    }));
    advance();
}

try {
    $('pattern').selectedIndex = 3; // Stationary at (690, 175).
    reset();
    advance();
    check(!samples.length, 'idle page moved without input');
    mouse(140, 130);
    mouse(300, 190);
    check(Math.abs(x - 300) < 1 && Math.abs(y - 190) < 1 && samples.at(-1).b === 0,
          'pointer movement without dragging');
    mouse(449, 175);
    check(x === hx && samples.at(-1).b === 0, 'outside range');
    mouse(451, 175);
    check(x > hx && samples.at(-1).b > 0, 'inside range');
    mouse(610, 175);
    const before = x;
    advance();
    check(x > before, 'still hand stopped the route');
    mouse(325, 120);
    check(x === hx && y === hy, 'pull away');
    $('strength').value = 0;
    mouse(620, 150);
    check(x === hx && y === hy && !samples.at(-1).b, 'zero strength');
    $('strength').value = 65;
    arena.dispatchEvent(new PointerEvent('pointerleave'));
    advance();
    check(!samples.length && !engaged, 'leave did not release');
    $('pattern').selectedIndex = 0;
    reset();
    for (let i = 0; i < 100; ++i) mouse(tx - 70, ty + 16);
    check(samples.at(-1).a > 0 && samples.some(p => p.b > 0) &&
          Math.hypot(x - tx, y - ty) < 40, 'moving target');
    draw();
    document.body.dataset.result = 'PASS';
} catch (error) {
    document.body.dataset.result = String(error);
}
