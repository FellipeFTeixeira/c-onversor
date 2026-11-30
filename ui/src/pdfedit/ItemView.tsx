import { memo, type ReactElement } from "react";
import { arrowGeometry, PREVIEW_FONT_FAMILY } from "@/pdf/geometry";
import { boundsOf, layoutText, lineBaseline, type EItem } from "./model";
import { pathData } from "./shapes";

export interface Preview { dataUrl: string; width: number; height: number }

const TRANSPARENT = "transparent";

/** SVG rendering of one edit item in page points. Pointer events only when `interactive` (select / erase tools). */
export const ItemView = memo(function ItemView({ item, scale, interactive, preview, pop }: {
  item: EItem; scale: number; interactive: boolean; preview?: Preview; pop?: boolean;
}) {
  const hitW = (sw: number) => Math.max(sw, 10 / scale);
  const pe = interactive ? undefined : "none";
  let body: ReactElement | null = null;

  switch (item.type) {
    case "text": {
      const l = layoutText(item);
      const b = boundsOf(item);
      body = (
        <>
          {l.lines.map((line, i) => (
            <text key={i} x={item.x + l.dx[i]} y={lineBaseline(item, i)} fill={item.color} fillOpacity={item.opacity}
              fontFamily={PREVIEW_FONT_FAMILY[item.font]} fontSize={item.size} fontWeight={item.bold ? 700 : 400}
              fontStyle={item.italic ? "italic" : "normal"} style={{ whiteSpace: "pre" }} pointerEvents="none">{line || " "}</text>
          ))}
          <rect x={b.x} y={b.y} width={b.w} height={b.h} fill={TRANSPARENT} pointerEvents={pe ?? "all"} />
        </>
      );
      break;
    }
    case "image":
      body = (
        <>
          {preview ? (
            <image href={preview.dataUrl} x={item.x} y={item.y} width={item.width} height={item.height} preserveAspectRatio="none" opacity={item.opacity} pointerEvents="none" />
          ) : (
            <rect x={item.x} y={item.y} width={item.width} height={item.height} fill="#ccc" opacity={0.6} pointerEvents="none" />
          )}
          <rect x={item.x} y={item.y} width={item.width} height={item.height} fill={TRANSPARENT} pointerEvents={pe ?? "all"} />
        </>
      );
      break;
    case "ink": {
      const one = item.points.length === 1;
      body = (
        <>
          {one ? (
            <circle cx={item.points[0].x} cy={item.points[0].y} r={item.strokeWidth / 2} fill={item.color} fillOpacity={item.opacity} pointerEvents="none" />
          ) : (
            <path d={pathData(item.points)} fill="none" stroke={item.color} strokeOpacity={item.opacity} strokeWidth={item.strokeWidth}
              strokeLinecap="round" strokeLinejoin="round" pointerEvents="none" />
          )}
          <path d={pathData(item.points.length === 1 ? [item.points[0], { x: item.points[0].x + 0.01, y: item.points[0].y }] : item.points)} fill="none" stroke={TRANSPARENT}
            strokeWidth={hitW(item.strokeWidth)} strokeLinecap="round" strokeLinejoin="round" pointerEvents={pe ?? "stroke"} />
        </>
      );
      break;
    }
    case "rect": case "ellipse": {
      const cx = item.x + item.width / 2, cy = item.y + item.height / 2;
      const common = {
        fill: item.fillColor ?? "none", fillOpacity: item.opacity,
        stroke: item.strokeColor ?? "none", strokeOpacity: item.opacity, strokeWidth: item.strokeWidth,
      };
      const hitFill = item.fillColor ? "all" : "stroke";
      body = (
        <g transform={item.rotation ? `rotate(${item.rotation} ${cx} ${cy})` : undefined}>
          {item.type === "rect" ? (
            <>
              <rect x={item.x} y={item.y} width={item.width} height={item.height} {...common} pointerEvents="none" />
              <rect x={item.x} y={item.y} width={item.width} height={item.height} fill={TRANSPARENT} stroke={TRANSPARENT} strokeWidth={hitW(item.strokeWidth)} pointerEvents={pe ?? hitFill} />
            </>
          ) : (
            <>
              <ellipse cx={cx} cy={cy} rx={item.width / 2} ry={item.height / 2} {...common} pointerEvents="none" />
              <ellipse cx={cx} cy={cy} rx={item.width / 2} ry={item.height / 2} fill={TRANSPARENT} stroke={TRANSPARENT} strokeWidth={hitW(item.strokeWidth)} pointerEvents={pe ?? hitFill} />
            </>
          )}
        </g>
      );
      break;
    }
    case "line":
      body = (
        <>
          <line x1={item.from.x} y1={item.from.y} x2={item.to.x} y2={item.to.y} stroke={item.strokeColor ?? "#000"} strokeOpacity={item.opacity} strokeWidth={item.strokeWidth} pointerEvents="none" />
          <line x1={item.from.x} y1={item.from.y} x2={item.to.x} y2={item.to.y} stroke={TRANSPARENT} strokeWidth={hitW(item.strokeWidth)} pointerEvents={pe ?? "stroke"} />
        </>
      );
      break;
    case "arrow": {
      const g = arrowGeometry(item.from, item.to, item.strokeWidth);
      const col = item.strokeColor ?? "#000";
      body = (
        <>
          {g.shaft && <line x1={g.shaft[0].x} y1={g.shaft[0].y} x2={g.shaft[1].x} y2={g.shaft[1].y} stroke={col} strokeOpacity={item.opacity} strokeWidth={item.strokeWidth} pointerEvents="none" />}
          <polygon points={g.head.map((p) => `${p.x},${p.y}`).join(" ")} fill={col} fillOpacity={item.opacity} pointerEvents="none" />
          <line x1={item.from.x} y1={item.from.y} x2={item.to.x} y2={item.to.y} stroke={TRANSPARENT} strokeWidth={hitW(Math.max(item.strokeWidth, g.headLength))} pointerEvents={pe ?? "stroke"} />
        </>
      );
      break;
    }
    case "polygon": {
      const pts = item.points.map((p) => `${p.x},${p.y}`).join(" ");
      const filled = item.closed && !!item.fillColor;
      body = (
        <>
          {item.closed
            ? <polygon points={pts} fill={item.fillColor ?? "none"} fillOpacity={item.opacity} stroke={item.strokeColor ?? "none"} strokeOpacity={item.opacity} strokeWidth={item.strokeWidth} pointerEvents="none" />
            : <polyline points={pts} fill="none" stroke={item.strokeColor ?? "none"} strokeOpacity={item.opacity} strokeWidth={item.strokeWidth} pointerEvents="none" />}
          {item.closed
            ? <polygon points={pts} fill={TRANSPARENT} stroke={TRANSPARENT} strokeWidth={hitW(item.strokeWidth)} pointerEvents={pe ?? (filled ? "all" : "stroke")} />
            : <polyline points={pts} fill="none" stroke={TRANSPARENT} strokeWidth={hitW(item.strokeWidth)} pointerEvents={pe ?? "stroke"} />}
        </>
      );
      break;
    }
  }
  return <g data-item={item.id} className={pop ? "snap-pop" : undefined}>{body}</g>;
});
