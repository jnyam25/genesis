import type { Metadata } from "next";
import { Geist, Geist_Mono } from "next/font/google";
import "./globals.css";
import { TwinProvider } from "@/lib/twin/twin-context";
import { NavBar } from "@/components/dashboard/nav-bar";
import { ActionBar } from "@/components/controls/action-bar";
import { BypassBanner, SafetyBanner } from "@/components/safety/safety-banner";

const geistSans = Geist({
  variable: "--font-geist-sans",
  subsets: ["latin"],
});

const geistMono = Geist_Mono({
  variable: "--font-geist-mono",
  subsets: ["latin"],
});

export const metadata: Metadata = {
  title: "Genesis — Industrial Paint Mixing HMI",
  description: "Operator HMI for the Genesis paint mixing line.",
};

export default function RootLayout({
  children,
}: {
  children: React.ReactNode;
}) {
  return (
    <html
      lang="en"
      className={`${geistSans.variable} ${geistMono.variable} h-full antialiased`}
    >
      <body className="min-h-full flex flex-col bg-background text-foreground">
        <TwinProvider>
          <NavBar />
          <SafetyBanner />
          <BypassBanner />
          <ActionBar />
          {children}
        </TwinProvider>
      </body>
    </html>
  );
}
