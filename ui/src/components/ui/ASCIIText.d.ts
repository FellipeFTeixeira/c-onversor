import type { CSSProperties, JSX } from "react";

export type ASCIITextProps = {
  text?: string;
  asciiFontSize?: number;
  charset?: string;
  fontFamily?: string;
  fontWeight?: number | string;
  textColor?: string;
  colors?: string[];
  textScale?: number;
  blocks?: number;
  waves?: number;
  waveSpeed?: number;
  chroma?: number;
  tilt?: number;
  hueShift?: number;
  scramble?: number;
  clickRipple?: boolean;
  intro?: boolean;
  idle?: boolean;
  interactive?: boolean;
  paused?: boolean;
  theme?: "dark" | "light";
  className?: string;
  style?: CSSProperties;
};

export default function ASCIIText(props: ASCIITextProps): JSX.Element;
