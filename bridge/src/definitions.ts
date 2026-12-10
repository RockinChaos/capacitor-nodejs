export interface NativeBridge {
  emit: (args: NativeBridgePayloadData) => void;
  registerChannel: (channelName: string, callback: NativeBridgeCallback) => void;
}

export interface NativeBridgePayloadData {
  channelName: string;
  channelMessage: string;
}

export type NativeBridgeCallback = (args: NativeBridgePayloadData) => void;

export interface NativeMobileBinding {
  emit: (channelName: string, channelMessage: string) => void;
  registerChannel: (channelName: string, callback: (channelName: string, channelMessage: string) => void) => void;
}

export type Platform = NodeJS.Platform | 'android' | 'ios';
