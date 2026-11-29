import { useEffect, useRef, type CSSProperties } from "react";

export type HalftoneFlowProps = {
  /** When true the animation loop is stopped (the last frame stays on screen). */
  paused?: boolean;
  className?: string;
  style?: CSSProperties;
};

/**
 * Full-screen WebGL halftone background. The shader lives in public/halftone.html +
 * halftone.js (same origin) so the production CSP needs no 'unsafe-inline' scripts.
 * The iframe also pauses itself when the document is hidden or reduced motion is requested.
 */
export function HalftoneFlow({ paused = false, className, style }: HalftoneFlowProps) {
  const ref = useRef<HTMLIFrameElement>(null);
  const pausedRef = useRef(paused);
  pausedRef.current = paused;

  const post = () =>
    ref.current?.contentWindow?.postMessage({ type: "halftone", paused: pausedRef.current }, "*");

  useEffect(post, [paused]);

  return (
    <iframe
      ref={ref}
      className={className}
      title="Fundo animado"
      aria-hidden
      tabIndex={-1}
      src="./halftone.html"
      loading="eager"
      onLoad={post}
      style={{
        display: "block",
        width: "100%",
        height: "100%",
        border: 0,
        background: "#000",
        pointerEvents: "none",
        ...style,
      }}
    />
  );
}

export default HalftoneFlow;
