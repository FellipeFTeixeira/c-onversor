// Halftone flow background. Lives in its own document (loaded in an iframe) so the app
// CSP can keep script-src 'self' without 'unsafe-inline'.
// The parent controls it with postMessage({ type: "halftone", paused: boolean }).
(function () {
  var canvas = document.getElementById("glcanvas");
  var gl = canvas.getContext("webgl");
  if (!gl) return;

  var reduceMotion = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  var parentPaused = false;
  var raf = 0;
  var elapsed = 0; // seconds of animation time (excludes paused periods)
  var last = 0;

  function resize() {
    canvas.width = window.innerWidth;
    canvas.height = window.innerHeight;
    gl.viewport(0, 0, canvas.width, canvas.height);
    draw();
  }

  function compileShader(type, id) {
    var shader = gl.createShader(type);
    gl.shaderSource(shader, document.getElementById(id).textContent);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      console.error(gl.getShaderInfoLog(shader));
      gl.deleteShader(shader);
      return null;
    }
    return shader;
  }

  var program = gl.createProgram();
  gl.attachShader(program, compileShader(gl.VERTEX_SHADER, "vs"));
  gl.attachShader(program, compileShader(gl.FRAGMENT_SHADER, "fs"));
  gl.linkProgram(program);
  gl.useProgram(program);

  var positionBuffer = gl.createBuffer();
  gl.bindBuffer(gl.ARRAY_BUFFER, positionBuffer);
  gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, 1, 1, 1, -1, -1, 1, -1]), gl.STATIC_DRAW);
  var positionLocation = gl.getAttribLocation(program, "aVertexPosition");
  gl.enableVertexAttribArray(positionLocation);
  gl.vertexAttribPointer(positionLocation, 2, gl.FLOAT, false, 0, 0);
  var resolutionLocation = gl.getUniformLocation(program, "u_resolution");
  var timeLocation = gl.getUniformLocation(program, "u_time");

  function draw() {
    gl.uniform2f(resolutionLocation, canvas.width, canvas.height);
    gl.uniform1f(timeLocation, elapsed);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }

  function shouldRun() {
    return !parentPaused && !reduceMotion && document.visibilityState !== "hidden";
  }

  function frame(now) {
    raf = 0;
    if (!shouldRun()) return;
    elapsed += Math.min(0.1, (now - last) / 1000);
    last = now;
    draw();
    raf = requestAnimationFrame(frame);
  }

  function sync() {
    if (shouldRun()) {
      if (!raf) {
        last = performance.now();
        raf = requestAnimationFrame(frame);
      }
    } else if (raf) {
      cancelAnimationFrame(raf);
      raf = 0;
    }
  }

  window.addEventListener("resize", resize);
  document.addEventListener("visibilitychange", sync);
  window.addEventListener("message", function (e) {
    if (e.source !== window.parent || !e.data || e.data.type !== "halftone") return;
    parentPaused = !!e.data.paused;
    sync();
  });
  resize();
  sync();
})();
